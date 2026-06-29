#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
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

        // Byte-level progress for a big one-time region download:
        // (regionName, bytesSoFar, totalBytes). totalBytes is 0 until known.
        using TExtractProgress = std::function<void(const std::string&, int64_t, int64_t)>;

        // Ensure all the given tiles are available in the cache, downloading /
        // extracting whatever is missing. Reports progress as it goes.
        virtual void PrepareTiles(const std::vector<TTile>& tiles, const TProgress& progress) = 0;

        // Read a prepared tile's elements. Returns an empty element set if missing.
        virtual nlohmann::json FetchTile(const TTile& tile) = 0;

        // Pre-classified BINARY tile blob, if this source stores one (the PBF pack does).
        // nullopt means "no binary form — read JSON via FetchTile". An empty/short string
        // is treated as an empty tile by TOsmParser::AddBinaryTile. Lets a search skip
        // JSON parsing + tag re-classification (the dominant cost on dense areas).
        virtual std::optional<std::string> FetchTileBinary(const TTile& /*tile*/) {
            return std::nullopt;
        }

        // Optionally receive byte-level progress while a region extract downloads.
        // Sources that don't download large extracts (e.g. Overpass) ignore it.
        virtual void SetDownloadProgress(const TExtractProgress&) {}

        virtual ~ITileSource() = default;
    };
} // namespace NMoses
