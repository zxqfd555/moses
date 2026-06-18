#pragma once

#include <cstdint>
#include <vector>

#include "moses/formats/poi.h"
#include "moses/util/geo.h"

namespace NMoses {
    // A concrete route returned to the user. The polyline is the EXACT geometry we
    // found (rendered on the map and exported to GPX); the rest is summary stats.
    struct TRoute {
        std::vector<TGeoPoint> Polyline;

        double LengthMeters = 0.0;
        double ForestMeters = 0.0;         // length running through forest/wood
        double ElevationGainMeters = 0.0;  // total ascent (best-effort, from DEM)
        double ElevationLossMeters = 0.0;  // total descent (best-effort, from DEM)
        double Score = 0.0;
        int64_t FoundAtMs = 0;             // debug: ms into the solve when this was found

        std::vector<TPoi> VisitedPois;  // POIs that contributed to the score
        std::vector<TPoi> Amenities;    // convenience points along the way (not scored)
    };
} // namespace NMoses
