#pragma once

#include <string>
#include <vector>

#include "moses/graph/regions.h"
#include "moses/graph/tile_source.h"
#include "moses/util/geo.h"
#include "moses/util/http_client.h"

namespace NMoses {
    // Tile source backed by regional .osm.pbf extracts (Geofabrik). The first time
    // a search needs an area, we download that region's extract once (cached), then
    // make a single pass over it to produce exactly the tiles the search needs,
    // writing them to the same per-tile JSON cache the rest of the pipeline reads.
    // After that, tiles come straight from the cache — offline, no rate limits, and
    // re-tiling (if we ever change what we extract) needs no re-download.
    class TPbfTileSource : public ITileSource {
    public:
        TPbfTileSource(IHttpClient& http, std::string cacheDir,
                       double tileSizeDeg = DEFAULT_TILE_SIZE_DEG);

        void PrepareTiles(const std::vector<TTile>& tiles, const TProgress& progress) override;
        nlohmann::json FetchTile(const TTile& tile) override;
        void SetDownloadProgress(const TExtractProgress& progress) override {
            DownloadProgress = progress;
        }

        bool IsCached(const TTile& tile) const;

        // True if a region's extract is already on disk (so no download is needed).
        bool IsExtractPresent(const std::string& regionName) const;

    private:
        IHttpClient& Http;
        std::string CacheDir;
        double TileSizeDeg;
        const TRegionIndex& Regions;  // planet-wide point -> extract resolver
        TExtractProgress DownloadProgress;

        std::string TileCachePath(const TTile& tile) const;
        std::string ExtractPath(const std::string& regionName) const;

        // Download a region's extract if not already on disk. Returns its file path,
        // or empty on failure.
        std::string EnsureExtract(const std::string& regionName, const std::string& url);

        // One libosmium pass over `pbfPath`, writing each needed tile's JSON.
        void TileFromPbf(const std::string& pbfPath, const std::vector<TTile>& neededTiles,
                         const TProgress& progress, size_t& done, size_t total);
    };
} // namespace NMoses
