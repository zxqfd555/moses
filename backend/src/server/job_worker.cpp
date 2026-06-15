#include "moses/server/job_worker.h"

#include <algorithm>
#include <exception>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "moses/algorithms/path_finder.h"
#include "moses/algorithms/scorer.h"
#include "moses/algorithms/scoring_config.h"
#include "moses/algorithms/similarity.h"
#include "moses/formats/json.h"
#include "moses/graph/elevation.h"
#include "moses/graph/osm_parser.h"
#include "moses/graph/overpass.h"
#include "moses/graph/pbf_tile_source.h"
#include "moses/graph/tile_source.h"

namespace NMoses {
    namespace {
        // Load the user-managed "extra places" table into POIs. Each row carries a
        // coordinate, an optional kind, and a bonus (which may be negative).
        std::vector<TPoi> LoadExtraPlaces(IDurableStorage& storage) {
            std::vector<TPoi> places;
            for (const auto& row : storage.GetValues("places", {})) {
                try {
                    TPoi poi;
                    poi.Location = TGeoPoint{row.at("lat").get<double>(), row.at("lon").get<double>()};
                    poi.Kind = PoiKindFromName(row.value("kind", "other"));
                    poi.Name = row.value("name", "");
                    if (row.contains("bonus")) {
                        poi.OverrideBonus = row.at("bonus").get<double>();
                    }
                    places.push_back(poi);
                } catch (const std::exception& e) {
                    spdlog::warn("places: skipping malformed row: {}", e.what());
                }
            }
            return places;
        }

        // Tiles the search needs: a circle around the start for loops, an ellipse
        // with foci start/end for A->B routes.
        std::vector<TTile> RegionTiles(const TRouteRequest& req, double tileSizeDeg, double margin) {
            if (req.IsLoop()) {
                return TilesForCircle(req.Start, req.MaxLengthMeters / 2.0 + margin, tileSizeDeg);
            }
            return TilesForEllipse(req.Start, *req.End, req.MaxLengthMeters + margin, tileSizeDeg);
        }
    } // namespace

    TJobWorker::TJobWorker(IDurableStorage& storage, IHttpClient& http, TConfig config)
        : Storage(storage)
        , Http(http)
        , Config(config)
    {
    }

    TJobWorker::~TJobWorker() {
        Stopping = true;
        Cv.notify_all();
        for (std::thread& t : Threads) {
            if (t.joinable()) {
                t.join();
            }
        }
    }

    void TJobWorker::Start() {
        for (unsigned i = 0; i < std::max(1u, Config.ThreadCount); ++i) {
            Threads.emplace_back([this] { WorkerLoop(); });
        }
    }

    void TJobWorker::Enqueue(const std::string& token) {
        {
            std::lock_guard<std::mutex> lock(Mutex);
            Queue.push(token);
        }
        Cv.notify_one();
    }

    void TJobWorker::WorkerLoop() {
        while (true) {
            std::string token;
            {
                std::unique_lock<std::mutex> lock(Mutex);
                Cv.wait(lock, [this] { return Stopping || !Queue.empty(); });
                if (Stopping && Queue.empty()) {
                    return;
                }
                token = Queue.front();
                Queue.pop();
            }
            try {
                Process(token);
            } catch (const std::exception& e) {
                spdlog::error("job {}: unhandled exception: {}", token, e.what());
                Storage.SetValue("jobs", token, {{"state", "error"}, {"error", e.what()}});
            }
        }
    }

    void TJobWorker::Process(const std::string& token) {
        auto jobDoc = Storage.GetByKey("jobs", token);
        if (!jobDoc) {
            spdlog::warn("job {}: not found in storage", token);
            return;
        }
        // Keep the original request around so each storage update preserves it.
        nlohmann::json doc = *jobDoc;
        const TRouteRequest request = doc.at("request").get<TRouteRequest>();

        auto setState = [&](const std::string& state) {
            doc["state"] = state;
            Storage.SetValue("jobs", token, doc);
        };

        // --- Prepare: download tiles and build the graph (NOT timed) ---
        setState("preparing");
        const std::vector<TTile> tiles =
            RegionTiles(request, Config.TileSizeDeg, Config.RegionMarginMeters);
        doc["tilesTotal"] = tiles.size();
        Storage.SetValue("jobs", token, doc);
        spdlog::info("job {}: region needs {} tiles (source={})", token, tiles.size(),
                     Config.TileSource);

        // Pick the tile source: a regional PBF extract (default) or per-tile
        // Overpass queries. Both write the same per-tile cache the parser reads.
        std::unique_ptr<ITileSource> source;
        if (Config.TileSource == "overpass") {
            source = std::make_unique<TOverpassDownloader>(
                Http, Config.CacheDir, Config.OverpassEndpoint, Config.TileSizeDeg, Config.OverpassRetry);
        } else {
            source = std::make_unique<TPbfTileSource>(Http, Config.CacheDir, Config.TileSizeDeg);
        }

        // Download/extract whatever is missing, reporting progress to storage.
        source->PrepareTiles(tiles, [&](size_t prepared, size_t total) {
            if (prepared % 4 == 0 || prepared == total) {
                doc["tilesDone"] = prepared;
                Storage.SetValue("jobs", token, doc);
            }
        });

        TOsmParser parser;
        for (const TTile& tile : tiles) {
            parser.AddOverpassJson(source->FetchTile(tile));
        }
        const TGraph graph = parser.Build();
        spdlog::info("job {}: graph has {} nodes / {} edges", token, graph.NodeCount(),
                     graph.EdgeCount());
        if (graph.NodeCount() == 0 || !graph.NearestNode(request.Start, 2000.0)) {
            doc["state"] = "done";
            doc["routes"] = nlohmann::json::array();
            doc["message"] = "No walkable map data was found near the start point.";
            Storage.SetValue("jobs", token, doc);
            return;
        }

        // --- Solve: bounded by the time budget, started only now ---
        const TScoringConfig scoringConfig = TScoringConfig::LoadFromFile(Config.ScoringConfigPath);
        const std::vector<TPoi> extraPlaces = LoadExtraPlaces(Storage);
        TRouteScorer scorer(graph, scoringConfig, extraPlaces);

        const double solveSeconds =
            std::clamp(request.MaxSolveSeconds, 1.0, Config.MaxSolveSecondsCap);

        std::unique_ptr<IPathFinder> finder = CreatePathFinder(request.Solver);
        if (!finder) {
            spdlog::warn("job {}: unknown solver '{}', using branch_and_bound", token, request.Solver);
            finder = CreatePathFinder("branch_and_bound");
        }

        setState("solving");
        TTimeBudget budget = TTimeBudget::FromSeconds(solveSeconds);
        TSearchResult search = finder->Find(request, graph, scorer, budget);
        // How long solving actually took — lets the user see if it finished before
        // the time limit (so raising the limit wouldn't help for this query).
        const int64_t solveMs = budget.Elapsed().count();

        // --- Post-process: pick distinct routes, add elevation ---
        // How many routes to return: the request value, clamped to a sane ceiling.
        const size_t maxRoutes =
            std::clamp<size_t>(static_cast<size_t>(request.MaxRoutes), 1, Config.MaxRoutes);
        std::vector<TRouteCandidate> distinct =
            SelectDistinctRoutes(std::move(search.Candidates), graph, maxRoutes);

        TElevation elevation(Http, Config.ElevationCachePath);
        nlohmann::json routesJson = nlohmann::json::array();
        for (const TRouteCandidate& cand : distinct) {
            TRoute route = TRouteScorer::ToRoute(cand.Scored);
            // Annotate the finished route with every convenience amenity along it
            // (all water, toilets, picnic tables) — independent of scoring caps.
            route.Amenities =
                FindPoisAlongPolyline(route.Polyline, graph.Amenities(), scoringConfig.PoiVisitRadiusMeters);
            elevation.FillRouteElevation(route);
            routesJson.push_back(route);
        }

        doc["state"] = "done";
        doc["routes"] = routesJson;
        doc["nodesExplored"] = search.NodesExplored;
        doc["solveMs"] = solveMs;
        Storage.SetValue("jobs", token, doc);
        spdlog::info("job {}: done, {} distinct routes (explored {})", token, routesJson.size(),
                     search.NodesExplored);
    }
} // namespace NMoses
