#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

#include "moses/formats/route_request.h"
#include "moses/graph/overpass.h"
#include "moses/storage/durable_storage.h"
#include "moses/util/geo.h"
#include "moses/util/http_client.h"

namespace NMoses {
    // Runs route searches asynchronously. The HTTP layer writes a "pending" job to
    // storage and hands its token here; a pool of worker threads picks it up,
    // downloads the map tiles, runs the chosen solver under a time budget, and
    // writes the results back to storage. The frontend polls storage via the API.
    //
    // Job lifecycle (state field in the "jobs" table):
    //   pending -> preparing (downloading tiles, building graph)
    //           -> solving   (running the solver under the time budget)
    //           -> done      (routes available) | error (message available)
    class TJobWorker {
    public:
        // One region whose extract must be downloaded before a request can run.
        struct TRegionDownload {
            std::string Name;
            int ApproxSizeMb = 0;
        };

        struct TConfig {
            std::string CacheDir = "maps_cache";
            std::string ScoringConfigPath = "config/scoring.json";
            std::string ElevationCachePath = "maps_cache/elevation.json";
            // Where map tiles come from: "pbf" (download a regional extract once,
            // then tile locally — default) or "overpass" (per-tile online queries).
            std::string TileSource = "pbf";
            std::string OverpassEndpoint = "https://overpass-api.de/api/interpreter";
            // Larger than the geo default: fewer, bigger Overpass queries means fewer
            // requests and far less chance of hitting the public rate limit.
            double TileSizeDeg = 0.05;
            double RegionMarginMeters = 500.0;   // padding around the search region
            size_t MaxRoutes = 20;               // hard ceiling on routes returned
            double MaxSolveSecondsCap = 60.0;    // hard ceiling on solver time
            bool PruneDeadEnds = true;           // strip no-POI dead-end tails from the graph
            unsigned ThreadCount = 2;
            TOverpassRetryPolicy OverpassRetry{};  // rate-limit handling
        };

        TJobWorker(IDurableStorage& storage, IHttpClient& http, TConfig config);
        ~TJobWorker();

        // Start the worker threads.
        void Start();

        // Hand a token (whose "pending" job is already in storage) to the pool.
        void Enqueue(const std::string& token);

        // Regions whose extract is not yet on disk and would have to be downloaded
        // to serve this request (empty when everything needed is already cached).
        // A purely local check — no network — so the UI can prompt before starting.
        std::vector<TRegionDownload> PlanDownload(const TRouteRequest& request) const;

    private:
        IDurableStorage& Storage;
        IHttpClient& Http;
        TConfig Config;

        std::vector<std::thread> Threads;
        std::queue<std::string> Queue;
        std::mutex Mutex;
        std::condition_variable Cv;
        std::atomic<bool> Stopping{false};

        void WorkerLoop();
        void Process(const std::string& token);
    };
} // namespace NMoses
