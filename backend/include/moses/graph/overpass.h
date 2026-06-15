#pragma once

#include <string>

#include <nlohmann/json.hpp>

#include "moses/graph/tile_source.h"
#include "moses/util/geo.h"
#include "moses/util/http_client.h"

namespace NMoses {
    // How hard to retry Overpass requests. The public endpoint rate-limits hard
    // (429); be patient so a tile eventually succeeds and gets cached for good,
    // instead of failing (uncached) and being re-downloaded on every run.
    struct TOverpassRetryPolicy {
        int MaxAttempts = 6;       // total tries before giving up on a tile
        int BaseBackoffMs = 5000;  // backoff grows: base, 2*base, 3*base, ...
        int PoliteDelayMs = 1500;  // pause after each network call (be nice)
    };

    // Downloads OSM data one tile at a time from an Overpass API endpoint and
    // caches the raw JSON on disk. A tile already on disk is read back instead of
    // re-downloaded, so the cache grows lazily and is reused across runs (the
    // product requirement: download the minimum, never twice).
    class TOverpassDownloader : public ITileSource {
    public:
        TOverpassDownloader(IHttpClient& http, std::string cacheDir,
                            std::string endpoint = "https://overpass-api.de/api/interpreter",
                            double tileSizeDeg = DEFAULT_TILE_SIZE_DEG,
                            TOverpassRetryPolicy retry = {});

        // ITileSource: pre-download every missing tile (with progress).
        void PrepareTiles(const std::vector<TTile>& tiles, const TProgress& progress) override;

        // Returns the parsed Overpass JSON for a tile. Reads the disk cache if
        // present; otherwise queries Overpass and writes the cache. On a network or
        // server error it logs a warning and returns an empty element set, so one
        // bad tile does not abort the whole search.
        nlohmann::json FetchTile(const TTile& tile) override;

        // True if the tile is already cached on disk (no network needed).
        bool IsCached(const TTile& tile) const;

        // The Overpass QL query for a tile — exposed for testing.
        std::string BuildQuery(const TTile& tile) const;

    private:
        IHttpClient& Http;
        std::string CacheDir;
        std::string Endpoint;
        double TileSizeDeg;
        TOverpassRetryPolicy Retry;

        std::string CachePath(const TTile& tile) const;
    };
} // namespace NMoses
