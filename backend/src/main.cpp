// Entry point for the moses API server. Wires the durable storage, the outbound
// HTTP client, the geocoder, the asynchronous job worker, and the HTTP API.
//
// Configuration is read from environment variables so nothing is hard-coded:
//   MOSES_HOST        bind address           (default 0.0.0.0)
//   MOSES_PORT        bind port              (default 8080)
//   MOSES_DB          sqlite file            (default moses.sqlite)
//   MOSES_CACHE_DIR   OSM shard cache dir    (default maps_cache)
//   MOSES_CONFIG      scoring config path    (default config/scoring.json)
//   MOSES_STATIC_DIR  built frontend to serve (default: none)
//   MOSES_THREADS     worker threads         (default 2)
//   MOSES_PRUNE_DEADENDS strip no-POI dead-end tails from the graph (default 1; 0=off)

#include <cstdlib>
#include <memory>
#include <string>

#include <spdlog/spdlog.h>

#include "moses/graph/pbf_tile_source.h"
#include "moses/server/geocode.h"
#include "moses/server/http_server.h"
#include "moses/server/job_worker.h"
#include "moses/storage/sqlite_storage.h"
#include "moses/util/http_client.h"

namespace {
    std::string Env(const char* name, const std::string& fallback) {
        const char* value = std::getenv(name);
        return value ? std::string(value) : fallback;
    }

    // Offline pre-generation of every tile covering a Geofabrik region into the cache.
    // With MOSES_TILE_PACK set the tiles go into one packed .dat + .sqlite (~2 inodes)
    // instead of one JSON file per tile. Tile size MUST match the server's job worker
    // (MOSES_TILE_SIZE, default 0.05) or the pre-generated tiles won't be found.
    int RunPrepare(const std::string& regionName) {
        using namespace NMoses;
        const std::string cacheDir = Env("MOSES_CACHE_DIR", "maps_cache");
        const double tileSize = std::stod(Env("MOSES_TILE_SIZE", "0.05"));
        // Default the extract-size cap so a border tile can't pull a multi-GB foreign
        // extract that OOMs a small box (the search path leaves it unset = unlimited).
        if (!std::getenv("MOSES_PREPARE_MAX_EXTRACT_MB")) {
            setenv("MOSES_PREPARE_MAX_EXTRACT_MB", "1500", 0);
        }
        spdlog::info("prepare: region='{}' cache='{}' tileSize={} pack='{}' maxExtractMb={}",
                     regionName, cacheDir, tileSize, Env("MOSES_TILE_PACK", "(none, per-file)"),
                     Env("MOSES_PREPARE_MAX_EXTRACT_MB", "0"));

        std::unique_ptr<IHttpClient> http = CreateCurlHttpClient();
        TPbfTileSource source(*http, cacheDir, tileSize);
        source.SetDownloadProgress([](const std::string& region, int64_t now, int64_t total) {
            if (total > 0) {
                spdlog::info("prepare: downloading {} {}%", region, now * 100 / total);
            }
        });
        size_t lastPct = 101;
        const size_t n = source.PrepareRegion(regionName, [&](size_t done, size_t total) {
            const size_t pct = total ? done * 100 / total : 100;
            if (pct != lastPct) {
                spdlog::info("prepare: {}% ({}/{})", pct, done, total);
                lastPct = pct;
            }
        });
        if (n == 0) {
            spdlog::error("prepare: nothing prepared for '{}'", regionName);
            return 1;
        }
        spdlog::info("prepare: done — {} tiles covered for '{}'", n, regionName);
        return 0;
    }
} // namespace

int main(int argc, char** argv) {
    using namespace NMoses;

    // CLI: `moses_server --prepare <region>` pre-generates a region's tiles, then exits.
    if (argc >= 2 && std::string(argv[1]) == "--prepare") {
        if (argc < 3) {
            spdlog::error("usage: moses_server --prepare <geofabrik-region-id>");
            return 2;
        }
        return RunPrepare(argv[2]);
    }

    const std::string host = Env("MOSES_HOST", "0.0.0.0");
    const int port = std::stoi(Env("MOSES_PORT", "8080"));
    const std::string dbPath = Env("MOSES_DB", "moses.sqlite");
    const std::string cacheDir = Env("MOSES_CACHE_DIR", "maps_cache");
    const std::string configPath = Env("MOSES_CONFIG", "config/scoring.json");
    const std::string staticDir = Env("MOSES_STATIC_DIR", "");
    const unsigned threads = static_cast<unsigned>(std::stoul(Env("MOSES_THREADS", "2")));

    spdlog::info("moses starting (db={}, cache={}, config={})", dbPath, cacheDir, configPath);

    TSqliteStorage storage(dbPath);
    std::unique_ptr<IHttpClient> http = CreateCurlHttpClient();

    TGeocoder geocoder(*http);

    TJobWorker::TConfig workerConfig;
    workerConfig.CacheDir = cacheDir;
    workerConfig.ScoringConfigPath = configPath;
    workerConfig.ElevationCachePath = cacheDir + "/elevation.json";
    workerConfig.TileSource = Env("MOSES_TILE_SOURCE", "pbf");  // "pbf" or "overpass"
    workerConfig.OverpassEndpoint =
        Env("MOSES_OVERPASS_ENDPOINT", "https://overpass-api.de/api/interpreter");
    workerConfig.ThreadCount = threads;
    workerConfig.PruneDeadEnds = Env("MOSES_PRUNE_DEADENDS", "1") != "0";
    TJobWorker worker(storage, *http, workerConfig);
    worker.Start();

    THttpServer server(storage, geocoder, worker, staticDir);
    server.Run(host, port);
    return 0;
}
