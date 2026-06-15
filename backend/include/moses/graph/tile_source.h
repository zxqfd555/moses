#pragma once

#include <functional>
#include <vector>

#include <nlohmann/json.hpp>

#include "moses/util/geo.h"

namespace NMoses {
    // Where map tiles come from. Two implementations:
    //   - TOverpassDownloader: one Overpass query per tile (online, rate-limited).
    //   - TPbfTileSource:      one regional .osm.pbf downloaded once, then tiled
    //                          locally (offline after the first download).
    //
    // Both write the same Overpass-shaped per-tile JSON into the cache, so the rest
    // of the pipeline (TOsmParser) does not care which source produced a tile.
    class ITileSource {
    public:
        // Progress callback: (preparedCount, totalCount).
        using TProgress = std::function<void(size_t, size_t)>;

        // Ensure all the given tiles are available in the cache, downloading /
        // extracting whatever is missing. Reports progress as it goes.
        virtual void PrepareTiles(const std::vector<TTile>& tiles, const TProgress& progress) = 0;

        // Read a prepared tile's elements. Returns an empty element set if missing.
        virtual nlohmann::json FetchTile(const TTile& tile) = 0;

        virtual ~ITileSource() = default;
    };
} // namespace NMoses
