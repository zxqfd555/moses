#include "moses/solver/path_finder.h"

#include <cstdlib>

#include "moses/solver/poi_combination.h"

namespace NMoses {
    std::unique_ptr<IPathFinder> CreatePathFinder(const std::string& name) {
        // POI combination is the only solver. Any other (or empty) name falls back
        // to it, so callers always get a working finder.
        (void)name;
        TPoiCombinationParams params;
        // Optional A/B knob: cap the max POIs visited per route (anchor points). Lets
        // us measure quality/speed at 3 vs the default 4 without a rebuild.
        if (const char* v = std::getenv("MOSES_MAX_STOPS"); v && *v) {
            if (const long n = std::strtol(v, nullptr, 10); n > 0) {
                params.MaxStops = static_cast<size_t>(n);
            }
        }
        return std::make_unique<TPoiCombinationFinder>(params);
    }
} // namespace NMoses
