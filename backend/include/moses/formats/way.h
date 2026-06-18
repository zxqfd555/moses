#pragma once

#include <string_view>

namespace NMoses {
    // The walking-surface class of an edge. Maps to per-meter scoring weights:
    // a major road is dull (1), a minor road less so (3), a car-free path is best
    // (6). See config/scoring.json.
    enum class EWayKind {
        MajorHighway,  // motorway/trunk/primary/secondary — big through roads
        MinorRoad,     // residential/tertiary/service — small roads cars may use
        Path,          // footway/path/track/cycleway — no cars
        Unknown,       // anything we could not classify (treated as MinorRoad)
    };

    // Extra, additive attributes of an edge. Several may hold at once (e.g. a path
    // along a river is Path + AlongWater) and their per-meter bonuses stack.
    struct TWayAttributes {
        bool AlongWater = false;  // runs along a water-body shore / riverside
        // Park and forest are mutually exclusive (forest wins). Each carries its own
        // equal per-meter bonus; InForest also drives the "% forest" route stat.
        bool InPark = false;      // through a park (and NOT a forest)
        bool InForest = false;    // through forest / wood

        bool operator==(const TWayAttributes& other) const = default;
    };

    inline std::string_view WayKindName(EWayKind kind) {
        switch (kind) {
            case EWayKind::MajorHighway: return "majorHighway";
            case EWayKind::MinorRoad:    return "minorRoad";
            case EWayKind::Path:         return "path";
            case EWayKind::Unknown:      return "unknown";
        }
        return "unknown";
    }
} // namespace NMoses
