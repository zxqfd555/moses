#include "moses/server/job_worker.h"

#include <algorithm>
#include <ctime>
#include <exception>
#include <set>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "moses/solver/path_finder.h"
#include "moses/solver/scorer.h"
#include "moses/solver/scoring_config.h"
#include "moses/solver/similarity.h"
#include "moses/formats/json.h"
#include "moses/graph/elevation.h"
#include "moses/graph/osm_parser.h"
#include "moses/graph/overpass.h"
#include "moses/graph/pbf_tile_source.h"
#include "moses/graph/regions.h"
#include "moses/graph/tile_source.h"

namespace NMoses {
    namespace {
        // Collapse POIs that are clearly the same place mapped more than once (same
        // non-empty name, e.g. a fort with several building outlines) so the map
        // doesn't show duplicate icons on one spot. Unnamed POIs are always kept.
        std::vector<TPoi> DedupNamedPois(std::vector<TPoi> pois) {
            std::set<std::string> seenNames;
            std::vector<TPoi> out;
            out.reserve(pois.size());
            for (TPoi& poi : pois) {
                if (!poi.Name.empty() && !seenNames.insert(poi.Name).second) {
                    continue;  // already kept one with this name
                }
                out.push_back(std::move(poi));
            }
            return out;
        }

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

    std::vector<TJobWorker::TRegionDownload> TJobWorker::PlanDownload(
        const TRouteRequest& request) const {
        std::vector<TRegionDownload> plan;
        // Only the PBF source downloads big one-time extracts; Overpass fetches small
        // per-tile queries on the fly, so there is nothing to confirm up front.
        if (Config.TileSource != "pbf") {
            return plan;
        }
        const std::vector<TTile> tiles =
            RegionTiles(request, Config.TileSizeDeg, Config.RegionMarginMeters);
        const TPbfTileSource source(Http, Config.CacheDir, Config.TileSizeDeg);
        const TRegionIndex& index = GetRegionIndex(Http, Config.CacheDir);
        std::set<std::string> seen;
        for (const TTile& tile : tiles) {
            if (source.IsCached(tile)) {
                continue;  // tile JSON already extracted — no extract needed
            }
            const TRegion* region = index.RegionForTile(tile, Config.TileSizeDeg);
            if (!region || source.IsExtractPresent(region->Name)) {
                continue;  // outside coverage (oceans) or extract already on disk
            }
            if (!seen.insert(region->Name).second) {
                continue;
            }
            // Ask the server how big this one-time download is (best-effort HEAD).
            int sizeMb = 0;
            const long long bytes = Http.ContentLength(region->Url);
            if (bytes > 0) {
                sizeMb = static_cast<int>(bytes / (1024 * 1024));
            }
            plan.push_back({region->Name, sizeMb});
        }
        return plan;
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

        // Everything useful for diagnosing this request later from its ID alone:
        // the full request, then tiles/regions/graph/outcome as we learn them. Stored
        // in the job doc under "debug" so a request ID is enough to investigate.
        doc["debug"]["requestId"] = token;
        doc["debug"]["start"] = {request.Start.Lat, request.Start.Lon};
        if (!request.IsLoop()) {
            doc["debug"]["end"] = {request.End->Lat, request.End->Lon};
        }
        doc["debug"]["isLoop"] = request.IsLoop();
        doc["debug"]["minLengthMeters"] = request.MinLengthMeters;
        doc["debug"]["maxLengthMeters"] = request.MaxLengthMeters;
        doc["debug"]["maxRoutes"] = request.MaxRoutes;
        doc["debug"]["maxSolveSeconds"] = request.MaxSolveSeconds;
        doc["debug"]["solver"] = request.Solver;
        doc["debug"]["tileSource"] = Config.TileSource;
        doc["debug"]["createdAt"] = static_cast<int64_t>(std::time(nullptr));

        auto setState = [&](const std::string& state) {
            doc["state"] = state;
            Storage.SetValue("jobs", token, doc);
        };

        // --- Prepare: download tiles and build the graph (NOT timed) ---
        using TStageClock = std::chrono::steady_clock;
        const auto stageMs = [](TStageClock::time_point a, TStageClock::time_point b) {
            return std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count();
        };
        const auto stReq0 = TStageClock::now();
        setState("preparing");
        const std::vector<TTile> tiles =
            RegionTiles(request, Config.TileSizeDeg, Config.RegionMarginMeters);
        doc["tilesTotal"] = tiles.size();

        // Which Geofabrik extracts cover these tiles, and how many fall outside all
        // coverage (oceans / unmapped) — the usual cause of "no map data". Only the
        // PBF source has a region concept; Overpass fetches any tile directly.
        std::set<std::string> regionsNeeded;
        size_t orphanTiles = 0;
        if (Config.TileSource == "pbf") {
            const TRegionIndex& index = GetRegionIndex(Http, Config.CacheDir);
            for (const TTile& tile : tiles) {
                if (const TRegion* region = index.RegionForTile(tile, Config.TileSizeDeg)) {
                    regionsNeeded.insert(region->Name);
                } else {
                    ++orphanTiles;
                }
            }
        }
        doc["debug"]["tilesTotal"] = tiles.size();
        doc["debug"]["tilesOutsideCoverage"] = orphanTiles;
        doc["debug"]["regionsNeeded"] =
            nlohmann::json(std::vector<std::string>(regionsNeeded.begin(), regionsNeeded.end()));
        Storage.SetValue("jobs", token, doc);
        spdlog::info("job {}: region needs {} tiles ({} outside coverage, source={})", token,
                     tiles.size(), orphanTiles, Config.TileSource);

        // Pick the tile source: a regional PBF extract (default) or per-tile
        // Overpass queries. Both write the same per-tile cache the parser reads.
        std::unique_ptr<ITileSource> source;
        if (Config.TileSource == "overpass") {
            source = std::make_unique<TOverpassDownloader>(
                Http, Config.CacheDir, Config.OverpassEndpoint, Config.TileSizeDeg, Config.OverpassRetry);
        } else {
            source = std::make_unique<TPbfTileSource>(Http, Config.CacheDir, Config.TileSizeDeg);
        }

        // Report byte-level progress while a region extract downloads (one-time, big).
        // Throttle storage writes to ~every 4 MB so we don't hammer the DB.
        int64_t lastWrittenBytes = -1;
        source->SetDownloadProgress([&](const std::string& region, int64_t now, int64_t total) {
            constexpr int64_t kWriteEvery = 4 * 1024 * 1024;
            const bool finished = total > 0 && now >= total;
            if (lastWrittenBytes >= 0 && !finished && now - lastWrittenBytes < kWriteEvery) {
                return;
            }
            lastWrittenBytes = now;
            doc["state"] = "downloading";
            doc["downloadRegion"] = region;
            doc["downloadBytes"] = now;
            doc["downloadTotalBytes"] = total;
            Storage.SetValue("jobs", token, doc);
        });

        // Download/extract whatever is missing, reporting progress to storage.
        const auto stTiles = TStageClock::now();
        source->PrepareTiles(tiles, [&](size_t prepared, size_t total) {
            if (prepared % 4 == 0 || prepared == total) {
                // The download (if any) is done by the time tiles are extracted.
                doc["state"] = "preparing";
                doc["tilesDone"] = prepared;
                Storage.SetValue("jobs", token, doc);
            }
        });
        const auto stPrepare = TStageClock::now();

        TOsmParser parser;
        parser.PruneDeadEnds = Config.PruneDeadEnds;  // drop no-POI dead-end tails
        for (const TTile& tile : tiles) {
            // Prefer the pre-classified binary tile (pack) — deserialize typed records,
            // no JSON parse / tag re-classification. Fall back to JSON (per-file/overpass).
            if (auto binary = source->FetchTileBinary(tile)) {
                parser.AddBinaryTile(*binary);
            } else {
                parser.AddOverpassJson(source->FetchTile(tile));
            }
        }
        const auto stFetch = TStageClock::now();
        const TGraph graph = parser.Build();
        const auto stBuild = TStageClock::now();
        spdlog::info("job {}: graph has {} nodes / {} edges", token, graph.NodeCount(),
                     graph.EdgeCount());
        doc["debug"]["graphNodes"] = graph.NodeCount();
        doc["debug"]["graphEdges"] = graph.EdgeCount();

        // Surface a clear reason when we cannot even anchor the route. We snap the
        // start (and, for A->B, the end) to the nearest walkable node; if that fails
        // the point is too far from any mapped road or trail.
        auto finishWithMessage = [&](const std::string& message) {
            doc["state"] = "done";
            doc["routes"] = nlohmann::json::array();
            doc["message"] = message;
            doc["debug"]["outcome"] = message;
            doc["debug"]["finishedAt"] = static_cast<int64_t>(std::time(nullptr));
            Storage.SetValue("jobs", token, doc);
        };
        if (graph.NodeCount() == 0) {
            // Distinguish "we don't cover this area" from "covered, but nothing
            // walkable here" — the former is by far the more common surprise.
            if (orphanTiles == tiles.size()) {
                finishWithMessage(
                    "We don't have map coverage for this area yet, so no route could be "
                    "built. (It falls outside the regions configured in regions.cpp.)");
            } else {
                finishWithMessage("No walkable map data was found for this area.");
            }
            return;
        }
        // Snap endpoints to routable, connected nodes (avoiding isolated fragments).
        const auto stSnap0 = TStageClock::now();
        const TGraph::TEndpointSnap snap = graph.SnapEndpoints(request.Start, request.End, 2000.0);
        const auto stSnap = TStageClock::now();
        doc["debug"]["startSnapped"] = snap.StartFound;
        doc["debug"]["endSnapped"] = snap.EndFound;
        doc["debug"]["startGoalConnected"] = snap.Connected;
        if (!snap.StartFound) {
            finishWithMessage(
                "Couldn't lock onto the start point: no walkable road or trail was found "
                "near it. Move the start a little or pick a spot closer to a path.");
            return;
        }
        if (!request.IsLoop() && !snap.EndFound) {
            finishWithMessage(
                "Couldn't lock onto the finish point: no walkable road or trail was found "
                "near it. Move the finish a little or pick a spot closer to a path.");
            return;
        }
        if (!snap.Connected) {
            // Both ends have nearby paths, but no walking route links them (they sit
            // on separate, disconnected path networks).
            finishWithMessage(
                "Start and finish aren't connected by the walking network here — they sit "
                "on separate paths with no route between them. Try points linked by the "
                "same roads or trails.");
            return;
        }

        // --- Solve: bounded by the time budget, started only now ---
        const TScoringConfig scoringConfig = TScoringConfig::LoadFromFile(Config.ScoringConfigPath);
        const std::vector<TPoi> extraPlaces = LoadExtraPlaces(Storage);
        TRouteScorer scorer(graph, scoringConfig, extraPlaces);

        const double solveSeconds =
            std::clamp(request.MaxSolveSeconds, 1.0, Config.MaxSolveSecondsCap);

        // Single solver; the factory never returns null.
        std::unique_ptr<IPathFinder> finder = CreatePathFinder(request.Solver);

        setState("solving");
        TTimeBudget budget = TTimeBudget::FromSeconds(solveSeconds);
        TSearchResult search = finder->Find(request, graph, scorer, budget);
        // How long solving actually took — lets the user see if it finished before
        // the time limit (so raising the limit wouldn't help for this query).
        const int64_t solveMs = budget.Elapsed().count();
        const auto stSolve = TStageClock::now();
        // Capture before SelectDistinctRoutes moves the candidate list out.
        const size_t candidatesFound = search.Candidates.size();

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
            route.FoundAtMs = cand.FoundAtMs;  // debug: when in the solve it appeared
            // Re-annotate the POIs shown on the map: every POI within the (uncapped)
            // annotation radius of the finished route gets an icon, so the user sees
            // everything they walk past — not just the spacing-capped scored set.
            // Scoring already happened during the search; this is display only.
            route.VisitedPois = DedupNamedPois(FindPoisAlongPolyline(
                route.Polyline, graph.Pois(), scoringConfig.RoutePoiAnnotationRadiusMeters));
            // A Wikipedia tag only counts for eligible kinds. Drop the link/flag on
            // everything else (e.g. fountains) so the card never renders it — the
            // scoring bonus is already gated the same way in TScoringConfig.
            for (TPoi& poi : route.VisitedPois) {
                if (!scoringConfig.IsWikipediaEligible(poi.Kind)) {
                    poi.WikipediaUrl.clear();
                    poi.OnWikipedia = false;
                }
            }
            // Annotate the finished route with every convenience amenity along it
            // (all water, toilets, picnic tables) — independent of scoring caps.
            route.Amenities =
                FindPoisAlongPolyline(route.Polyline, graph.Amenities(), scoringConfig.PoiVisitRadiusMeters);
            elevation.FillRouteElevation(route);
            routesJson.push_back(route);
        }
        const auto stPost = TStageClock::now();

        doc["state"] = "done";
        doc["routes"] = routesJson;
        // Never finish silently: if the solver came up empty, say why it might have.
        if (routesJson.empty()) {
            doc["message"] =
                "Couldn't build a route in the requested length range here. Try widening the "
                "min/max length, raising the solve time, or moving the start a little.";
        }
        doc["nodesExplored"] = search.NodesExplored;
        doc["solveMs"] = solveMs;
        doc["debug"]["nodesExplored"] = search.NodesExplored;
        doc["debug"]["aStarCalls"] = search.AStarCalls;
        doc["debug"]["contractedNodes"] = search.ContractedNodes;
        doc["debug"]["contractedEdges"] = search.ContractedEdges;
        doc["debug"]["precomputeMicros"] = search.PrecomputeMicros;
        doc["debug"]["dijkstraMicros"] = search.DijkstraMicros;
        doc["debug"]["legRouteMicros"] = search.LegRouteMicros;
        doc["debug"]["aStarMicros"] = search.AStarMicros;
        doc["debug"]["orderingMicros"] = search.OrderingMicros;
        doc["debug"]["incScoreMicros"] = search.IncScoreMicros;
        doc["debug"]["enrichMicros"] = search.EnrichMicros;
        doc["debug"]["aStarSearchMicros"] = search.AStarSearchMicros;
        doc["debug"]["aStarReconMicros"] = search.AStarReconMicros;
        doc["debug"]["aStarExpansions"] = search.AStarExpansions;
        doc["debug"]["aStarRelaxations"] = search.AStarRelaxations;
        doc["debug"]["solveMs"] = solveMs;
        doc["debug"]["routesReturned"] = routesJson.size();
        doc["debug"]["candidatesFound"] = candidatesFound;
        doc["debug"]["outcome"] = routesJson.empty() ? "no distinct routes" : "ok";
        doc["debug"]["finishedAt"] = static_cast<int64_t>(std::time(nullptr));
        Storage.SetValue("jobs", token, doc);
        const auto stStore = TStageClock::now();
        spdlog::info("job {}: done, {} distinct routes (explored {})", token, routesJson.size(),
                     search.NodesExplored);
        spdlog::info(
            "job {}: STAGES(ms) tiles={} prepare(cache)={} fetch+parse={} graphBuild={} snap={} "
            "solve={} post(dedup+elev)={} store={} | TOTAL req->resp={}",
            token, stageMs(stReq0, stTiles), stageMs(stTiles, stPrepare), stageMs(stPrepare, stFetch),
            stageMs(stFetch, stBuild), stageMs(stSnap0, stSnap), stageMs(stSnap, stSolve),
            stageMs(stSolve, stPost), stageMs(stPost, stStore), stageMs(stReq0, stStore));
    }
} // namespace NMoses
