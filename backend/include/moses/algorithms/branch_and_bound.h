#pragma once

#include "moses/algorithms/path_finder.h"

namespace NMoses {
    // Tunables for solver 1.
    struct TBranchAndBoundParams {
        size_t MaxBranching = 5;           // expand at most this many children per node
        size_t MaxPathNodes = 8000;        // hard cap on a single walk's length (nodes)
        size_t MaxCandidates = 400;        // stop recording once we have this many
        uint64_t BudgetCheckEvery = 2048;  // check the clock every N expansions
    };

    // Solver 1: a best-first, branch-and-bound walk enumeration from the start.
    //
    // It dives along the most promising edges first (high per-meter score, avoiding
    // already-walked ground) and prunes any branch that can no longer reach the
    // goal within the maximum length. To stay tractable on city-sized graphs it
    // expands only the top-K children at each node (bounded best-first), and stops
    // as soon as the time budget expires.
    class TBranchAndBoundFinder : public IPathFinder {
    public:
        explicit TBranchAndBoundFinder(TBranchAndBoundParams params = {}) : Params(params) {}

        TSearchResult Find(const TRouteRequest& request, const TGraph& graph,
                           const TRouteScorer& scorer, TTimeBudget& budget) override;

    private:
        TBranchAndBoundParams Params;
    };
} // namespace NMoses
