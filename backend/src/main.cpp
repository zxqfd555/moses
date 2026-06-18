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
#include <string>

#include <spdlog/spdlog.h>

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
} // namespace

int main() {
    using namespace NMoses;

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
