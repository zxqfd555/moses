#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "moses/graph/regions.h"
#include "moses/graph/tile_pack.h"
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
        std::optional<std::string> FetchTileBinary(const TTile& tile) override;
        void SetDownloadProgress(const TExtractProgress& progress) override {
            DownloadProgress = progress;
        }

        bool IsCached(const TTile& tile) const;

        // True if a region's extract is already on disk (so no download is needed).
        bool IsExtractPresent(const std::string& regionName) const;

        // Pre-generate every tile covering `regionName` into the cache (the pack if
        // MOSES_TILE_PACK is set, else per-file). Reuses PrepareTiles, so a multi-
        // sub-region area (e.g. France) is tiled one sub-extract at a time and never
        // held all in RAM at once. Returns the number of tiles covered.
        size_t PrepareRegion(const std::string& regionName, const TProgress& progress);

    private:
        IHttpClient& Http;
        std::string CacheDir;
        double TileSizeDeg;
        const TRegionIndex& Regions;  // planet-wide point -> extract resolver
        TExtractProgress DownloadProgress;
        // When MOSES_TILE_PACK is set, tiles are read/written through this packed
        // store (one .dat + one .sqlite, ~2 inodes) instead of one JSON file per tile.
        std::shared_ptr<TTilePack> Pack;

        std::string TileCachePath(const TTile& tile) const;
        std::string ExtractPath(const std::string& regionName) const;

        // Download a region's extract if not already on disk. Returns its file path,
        // or empty on failure.
        std::string EnsureExtract(const std::string& regionName, const std::string& url);

        // One libosmium pass over `pbfPath`, writing each tile in `persistTiles` (and
        // holding only those in RAM, so a big offline prep can bound memory by passing
        // batches). Ways are self-contained (emitted into every tile they touch), so the
        // result is independent of how tiles are batched. `done`/`total` drive progress.
        void TileFromPbf(const std::string& pbfPath, const std::vector<TTile>& persistTiles,
                         const TProgress& progress, size_t& done, size_t total);
    };
} // namespace NMoses
