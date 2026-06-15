#pragma once

#include <string>

#include "moses/server/geocode.h"
#include "moses/server/job_worker.h"
#include "moses/storage/durable_storage.h"

namespace NMoses {
    // The HTTP API. Thin request handlers over the storage, geocoder and worker:
    //   GET  /api/health
    //   GET  /api/geocode?q=&lang=
    //   POST /api/search                  -> { token }
    //   GET  /api/search/{token}          -> job document (state, routes, ...)
    //   GET  /api/route/{token}/{i}.gpx   -> GPX download
    // Optionally also serves the built frontend from `staticDir`.
    class THttpServer {
    public:
        THttpServer(IDurableStorage& storage, TGeocoder& geocoder, TJobWorker& worker,
                    std::string staticDir = "");

        // Blocks serving requests until the process is stopped.
        void Run(const std::string& host, int port);

    private:
        IDurableStorage& Storage;
        TGeocoder& Geocoder;
        TJobWorker& Worker;
        std::string StaticDir;
    };

    // Generate a random URL-safe token for a search job (exposed for testing).
    std::string GenerateToken();
} // namespace NMoses
