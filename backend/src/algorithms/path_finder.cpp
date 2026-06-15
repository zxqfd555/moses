#include "moses/algorithms/path_finder.h"

#include "moses/algorithms/poi_combination.h"

namespace NMoses {
    std::unique_ptr<IPathFinder> CreatePathFinder(const std::string& name) {
        // POI combination is the only solver. Any other (or empty) name falls back
        // to it, so callers always get a working finder.
        (void)name;
        return std::make_unique<TPoiCombinationFinder>();
    }
} // namespace NMoses
