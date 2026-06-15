#include "moses/algorithms/path_finder.h"

#include "moses/algorithms/branch_and_bound.h"
#include "moses/algorithms/poi_combination.h"

namespace NMoses {
    std::unique_ptr<IPathFinder> CreatePathFinder(const std::string& name) {
        if (name == "branch_and_bound") {
            return std::make_unique<TBranchAndBoundFinder>();
        }
        if (name == "poi_combination") {
            return std::make_unique<TPoiCombinationFinder>();
        }
        return nullptr;
    }
} // namespace NMoses
