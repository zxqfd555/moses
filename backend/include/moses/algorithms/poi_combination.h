#pragma once

#include "moses/algorithms/path_finder.h"

namespace NMoses {
    // How the solver enumerates candidate routes over the chosen stops. Both explore
    // the SAME set of orderings (so results match) — they differ only in efficiency.
    // Swap this to roll back the search strategy without touching anything else.
    enum class ESearchPolicy {
        PrefixDfs,    // recursive DFS: a shared prefix's route is built once (default)
        Combination,  // every subset x every ordering, each built from scratch (fallback)
    };

    // Tunables for solver 2.
    struct TPoiCombinationParams {
        size_t MaxCandidatePois = 10;  // most POIs considered as possible stops
        size_t MaxStops = 4;           // most POIs visited within one route
        uint64_t BudgetCheckEvery = 64;
        ESearchPolicy Policy = ESearchPolicy::PrefixDfs;
    };

    // Solver 2: choose WHICH points of interest to visit (and in what order) first,
    // then connect them.
    //
    // It enumerates small subsets and orderings of nearby POIs, cheaply pruning any
    // ordering whose straight-line leg sum already exceeds the maximum length. For a
    // surviving ordering it connects consecutive stops with an *attractiveness*-
    // weighted A* (the per-meter scores act as speeds, so a longer forest path is
    // preferred over a shorter road). Leg routes are cached and reused across
    // orderings. Stops when the time budget expires.
    class TPoiCombinationFinder : public IPathFinder {
    public:
        explicit TPoiCombinationFinder(TPoiCombinationParams params = {}) : Params(params) {}

        TSearchResult Find(const TRouteRequest& request, const TGraph& graph,
                           const TRouteScorer& scorer, TTimeBudget& budget) override;

    private:
        TPoiCombinationParams Params;
    };
} // namespace NMoses
