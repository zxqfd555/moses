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
        int64_t FoundAtMs = 0;  // debug: ms since the solve budget started when found
    };

    struct TSearchResult {
        std::vector<TRouteCandidate> Candidates;  // sorted best-score first
        uint64_t NodesExplored = 0;               // debug: full candidate routes built & scored
        uint64_t AStarCalls = 0;                  // debug: total A* runs (one per route leg)
        uint64_t ContractedNodes = 0;             // debug: nodes in the contracted A* graph
        uint64_t ContractedEdges = 0;             // debug: edges in the contracted A* graph
        uint64_t PrecomputeMicros = 0;            // debug: leg-router build time (contraction + Dijkstra)
        uint64_t DijkstraMicros = 0;              // debug: just the precompute Dijkstra passes
        // DFS stage breakdown (debug, microseconds):
        uint64_t LegRouteMicros = 0;              // TLegRouter::Route total (free-leg + A*)
        uint64_t AStarMicros = 0;                 // just the penalised A* within Route
        uint64_t OrderingMicros = 0;              // child-ordering heuristic
        uint64_t IncScoreMicros = 0;              // incremental scoring (push/pop/close)
        uint64_t EnrichMicros = 0;                // enrichment (from-scratch re-scoring)
        uint64_t AStarSearchMicros = 0;           // within A*: the graph search
        uint64_t AStarReconMicros = 0;            // within A*: path reconstruction
        uint64_t AStarExpansions = 0;             // total A* nodes expanded
        uint64_t AStarRelaxations = 0;            // total A* out-edges examined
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
