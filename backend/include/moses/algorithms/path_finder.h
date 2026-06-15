#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "moses/algorithms/scorer.h"
#include "moses/formats/route_request.h"
#include "moses/graph/graph.h"
#include "moses/util/time_budget.h"

namespace NMoses {
    // One candidate route produced by a solver: the node path plus its full score.
    struct TRouteCandidate {
        std::vector<uint32_t> Nodes;
        TScoredRoute Scored;
    };

    struct TSearchResult {
        std::vector<TRouteCandidate> Candidates;  // sorted best-score first
        uint64_t NodesExplored = 0;               // debug: how many states we visited
    };

    // Common interface for all solvers, so the server can swap them at will.
    // Implementations MUST respect `budget` (check it periodically and return their
    // best-so-far when it expires). The budget is started by the caller AFTER the
    // graph is ready, so download time is not charged here.
    class IPathFinder {
    public:
        virtual TSearchResult Find(const TRouteRequest& request, const TGraph& graph,
                                   const TRouteScorer& scorer, TTimeBudget& budget) = 0;
        virtual ~IPathFinder() = default;
    };

    // Factory for the route solver. There is a single solver ("poi_combination");
    // `name` is accepted for forward compatibility but any value yields it. Never
    // returns nullptr.
    std::unique_ptr<IPathFinder> CreatePathFinder(const std::string& name);
} // namespace NMoses
