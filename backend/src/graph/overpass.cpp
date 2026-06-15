#include "moses/graph/overpass.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include <spdlog/spdlog.h>

namespace NMoses {
    namespace {
        nlohmann::json EmptyResult() {
            return nlohmann::json{{"elements", nlohmann::json::array()}};
        }

        // Format a coordinate with enough precision for Overpass bbox filters.
        std::string Coord(double v) {
            std::ostringstream os;
            os.precision(7);
            os << std::fixed << v;
            return os.str();
        }
    } // namespace

    TOverpassDownloader::TOverpassDownloader(IHttpClient& http, std::string cacheDir,
                                             std::string endpoint, double tileSizeDeg,
                                             TOverpassRetryPolicy retry)
        : Http(http)
        , CacheDir(std::move(cacheDir))
        , Endpoint(std::move(endpoint))
        , TileSizeDeg(tileSizeDeg)
        , Retry(retry)
    {
    }

    std::string TOverpassDownloader::CachePath(const TTile& tile) const {
        // One file per tile. The tile-size tag keeps caches from different grid
        // resolutions from colliding, and the query-version tag invalidates old
        // caches whenever BuildQuery changes (so new tags are actually fetched).
        // Bump OVERPASS_QUERY_VERSION whenever BuildQuery gains/loses features.
        constexpr int OVERPASS_QUERY_VERSION = 2;
        std::ostringstream os;
        os << CacheDir << "/t" << static_cast<int>(TileSizeDeg * 1000) << "v" << OVERPASS_QUERY_VERSION
           << "_" << tile.X << "_" << tile.Y << ".json";
        return os.str();
    }

    bool TOverpassDownloader::IsCached(const TTile& tile) const {
        return std::filesystem::exists(CachePath(tile));
    }

    std::string TOverpassDownloader::BuildQuery(const TTile& tile) const {
        const TBoundingBox b = TileBounds(tile, TileSizeDeg);
        // Overpass bbox order is (south, west, north, east).
        const std::string bbox =
            Coord(b.MinLat) + "," + Coord(b.MinLon) + "," + Coord(b.MaxLat) + "," + Coord(b.MaxLon);

        std::ostringstream q;
        q << "[out:json][timeout:60];(";
        // Routable ways.
        q << "way[\"highway\"](" << bbox << ");";
        // Water features (for the "along water" bonus).
        q << "way[\"waterway\"](" << bbox << ");";
        q << "way[\"natural\"=\"water\"](" << bbox << ");";
        q << "way[\"natural\"=\"coastline\"](" << bbox << ");";
        // Parks / forests (for the "in park" bonus).
        q << "way[\"leisure\"~\"park|nature_reserve|garden\"](" << bbox << ");";
        q << "way[\"landuse\"~\"forest|recreation_ground|meadow\"](" << bbox << ");";
        q << "way[\"natural\"=\"wood\"](" << bbox << ");";
        // Points of interest. We fetch both nodes and ways: many POIs (castles,
        // churches, attractions, museums) are mapped as areas, not single nodes.
        q << "node[\"tourism\"](" << bbox << ");";
        q << "way[\"tourism\"](" << bbox << ");";
        q << "node[\"historic\"](" << bbox << ");";
        q << "way[\"historic\"](" << bbox << ");";
        q << "node[\"amenity\"=\"place_of_worship\"](" << bbox << ");";
        q << "way[\"amenity\"=\"place_of_worship\"](" << bbox << ");";
        q << "way[\"building\"~\"church|chapel|cathedral\"](" << bbox << ");";
        q << "node[\"natural\"~\"spring|peak|beach\"](" << bbox << ");";
        // Convenience amenities (water, toilets, picnic tables) for route annotation.
        q << "node[\"amenity\"~\"drinking_water|fountain|toilets|picnic_table\"](" << bbox << ");";
        q << "node[\"man_made\"~\"water_well|water_tap\"](" << bbox << ");";
        q << "node[\"leisure\"=\"picnic_table\"](" << bbox << ");";
        q << ");out geom;";
        return q.str();
    }

    void TOverpassDownloader::PrepareTiles(const std::vector<TTile>& tiles, const TProgress& progress) {
        size_t done = 0;
        for (const TTile& tile : tiles) {
            if (!IsCached(tile)) {
                FetchTile(tile);  // downloads + writes cache (result discarded)
            }
            if (progress) {
                progress(++done, tiles.size());
            }
        }
    }

    nlohmann::json TOverpassDownloader::FetchTile(const TTile& tile) {
        const std::string path = CachePath(tile);

        // 1) Disk cache hit — parse and return without touching the network.
        if (std::filesystem::exists(path)) {
            std::ifstream in(path);
            try {
                nlohmann::json j;
                in >> j;
                return j;
            } catch (const std::exception& e) {
                spdlog::warn("overpass: corrupt cache {} ({}), refetching", path, e.what());
            }
        }

        // 2) Query Overpass, retrying transient failures with backoff. The public
        // endpoint rate-limits (429) and sheds load (504) under pressure; a few
        // polite retries turn most of those into eventual successes.
        const std::string query = BuildQuery(tile);
        THttpResponse resp;
        for (int attempt = 1; attempt <= Retry.MaxAttempts; ++attempt) {
            resp = Http.Post(Endpoint, query, "text/plain");
            // Be a good citizen: pause between calls regardless of outcome.
            std::this_thread::sleep_for(std::chrono::milliseconds(Retry.PoliteDelayMs));

            if (resp.Ok()) {
                break;
            }
            const bool transient =
                resp.Status == 429 || resp.Status == 504 || resp.Status == 503 || resp.Status == 0;
            if (!transient || attempt == Retry.MaxAttempts) {
                spdlog::warn("overpass: tile ({},{}) failed after {} attempt(s): status={} err={}",
                             tile.X, tile.Y, attempt, resp.Status, resp.Error);
                return EmptyResult();
            }
            const int backoff = Retry.BaseBackoffMs * attempt;
            spdlog::info("overpass: tile ({},{}) status={}, retrying in {} ms ({}/{})", tile.X,
                         tile.Y, resp.Status, backoff, attempt, Retry.MaxAttempts);
            std::this_thread::sleep_for(std::chrono::milliseconds(backoff));
        }

        nlohmann::json parsed;
        try {
            parsed = nlohmann::json::parse(resp.Body);
        } catch (const std::exception& e) {
            spdlog::warn("overpass: tile ({},{}) bad JSON: {}", tile.X, tile.Y, e.what());
            return EmptyResult();
        }

        // 3) Persist to cache (best-effort; a failed write is non-fatal).
        try {
            std::filesystem::create_directories(CacheDir);
            std::ofstream out(path);
            out << resp.Body;
        } catch (const std::exception& e) {
            spdlog::warn("overpass: could not write cache {}: {}", path, e.what());
        }

        return parsed;
    }
} // namespace NMoses
