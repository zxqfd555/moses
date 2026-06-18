#pragma once

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "moses/algorithms/scoring_config.h"
#include "moses/graph/astar.h"
#include "moses/graph/contracted_graph.h"
#include "moses/graph/graph.h"

namespace NMoses {
    // The chains (by canonical key) a route has already walked. A leg is penalised on
    // any chain in here, which steers the way back onto fresh ground.
    using TUsedChains = std::unordered_set<uint64_t>;

    // One routed leg between two anchors, expanded to FULL-graph node ids (for scoring
    // and display) plus the contracted chains it crossed (for the revisit penalty).
    struct TLeg {
        bool Found = false;
        std::vector<uint32_t> FullNodes;  // full node ids, from..to inclusive
        std::vector<uint64_t> ChainKeys;  // chains traversed on this leg
    };

    // Routes attractiveness-weighted legs between anchor nodes.
    //
    // It works on a CONTRACTED copy of the graph (degree-2 chains collapsed), so A*
    // expands far fewer nodes. The "free" leg (no revisit penalty) between every pair
    // of anchors is precomputed by one Dijkstra rooted at each anchor — so most legs
    // cost no A* at all. A* runs ONLY when a leg's free path would retrace a chain the
    // route has already used; even then it uses the exact free distance-to-target as a
    // tight, admissible heuristic. All distances/costs are for one scoring config, so
    // they are filled once per search at construction.
    class TLegRouter {
    public:
        // `anchorNodes` are full-graph node ids that must survive contraction (start,
        // goal, every candidate stop) — every leg runs between two of them.
        TLegRouter(const TGraph& full, const TScoringConfig& cfg,
                   const std::vector<uint32_t>& anchorNodes, double revisitPenalty);

        // Map a full anchor id to its contracted-graph local id (it is always kept).
        uint32_t Local(uint32_t fullNode) const { return Cg_.Local(fullNode); }

        // The precomputed free (unpenalised) leg between two anchors.
        const TLeg& FreeLeg(uint32_t fromLocal, uint32_t toLocal) const;

        // Does this leg cross any chain already used? (Then its free path is no longer
        // optimal and Route() will re-run A* with the penalty.)
        static bool Retraces(const TLeg& leg, const TUsedChains& used);

        // Free (penalty-free) shortest *physical* distance, in metres, between two
        // anchors. This is a true lower bound on any route length passing through both
        // (a real path can only be longer), so the DFS can prune a prefix whose
        // metres-to-goal already overrun the length quota. INF if unreachable.
        double FreeMeters(uint32_t fromLocal, uint32_t toLocal) const;

        // The optimal leg honouring `used`: the free leg if it avoids every used chain,
        // otherwise a fresh penalised A*. Counts the A* runs it performs.
        TLeg Route(uint32_t fromLocal, uint32_t toLocal, const TUsedChains& used);

        uint64_t AStarCalls() const { return AStarCalls_; }
        uint64_t ContractedNodes() const { return Cg_.NodeCount(); }
        uint64_t ContractedEdges() const { return Cg_.EdgeCount(); }
        uint64_t DijkstraMicros() const { return DijkstraMicros_; }  // precompute Dijkstra time

    private:
        // Shortest-path tree (free cost) rooted at one anchor.
        struct TTree {
            std::vector<double> Dist;        // free cost root -> node (INF if none)
            std::vector<uint32_t> CameFrom;  // predecessor local node
        };

        void BuildTrees();                       // one Dijkstra per anchor; fills caches
        TTree Dijkstra(uint32_t source) const;   // free-cost shortest-path tree
        TLeg Reconstruct(const TTree& tree, uint32_t source, uint32_t target) const;
        TLeg PenalisedLeg(uint32_t fromLocal, uint32_t toLocal, const TUsedChains& used);

        // The cheapest contracted edge from->to under `used` (CostAgain on used chains,
        // else CostFirst) — the very edge Dijkstra/A* relaxed, recovered by reference so
        // we can expand its geometry. Returned by reference (it lives in the graph).
        const TContractedEdge& CheapestEdge(uint32_t fromLocal, uint32_t toLocal,
                                            const TUsedChains& used) const;

        void BuildMeters();                          // anchor<->anchor physical distances
        std::vector<double> DijkstraMeters(uint32_t source) const;  // free length-only dist

        TContractedGraph Cg_;
        std::vector<uint32_t> Anchors_;                 // local anchor ids
        std::unordered_map<uint32_t, size_t> AnchorIx_;  // local anchor id -> tree index
        std::vector<std::vector<double>> DistTo_;        // DistTo_[i] = free dist to Anchors_[i]
        std::vector<std::vector<double>> AnchorMeters_;  // [i][j] = free metres Anchors_[i]->[j]
        std::unordered_map<uint64_t, TLeg> FreeLegs_;    // (from<<32|to) -> free leg
        TAStarScratch AStarScratch_;                     // reused across all penalised A*
        mutable TIndexedMinHeap DijkstraHeap_;           // reused across all precompute Dijkstras
        uint64_t AStarCalls_ = 0;
        uint64_t DijkstraMicros_ = 0;                    // time in BuildTrees()+BuildMeters()
    };
} // namespace NMoses
