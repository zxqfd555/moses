#pragma once

#include <string>
#include <vector>

#include "moses/util/geo.h"

namespace NMoses {
    // A downloadable OSM region extract (Geofabrik .osm.pbf) and the area it covers.
    struct TRegion {
        std::string Name;        // short id, used for the cache filename
        std::string Url;         // Geofabrik .osm.pbf URL
        TBoundingBox Bounds;     // approximate coverage (edit freely to add regions)
    };

    // The regions we know how to download. Île-de-France is first (the primary
    // target); the neighbours let a hike near a regional border pull the adjacent
    // extract too. Bounds are approximate — extend this list to cover more areas.
    const std::vector<TRegion>& KnownRegions();

    // The region whose bounds contain a tile's centre, or nullptr if none is known.
    const TRegion* RegionForTile(const TTile& tile, double tileSizeDeg);
} // namespace NMoses
