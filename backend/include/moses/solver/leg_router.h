#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "moses/solver/scoring_config.h"
#include "moses/algorithms/astar.h"
#include "moses/solver/contracted_graph.h"
#include "moses/graph/graph.h"

namespace NMoses {
    // The chains a route has already walked, by DENSE ChainId. A leg is penalised on any
    // chain in here, steering the way back onto fresh ground. Membership is a generation-
    // stamped flag array: O(1) Has/Insert/Erase (array index, no hashing) AND O(1) Clear
    // (bump the generation) — it is queried per A* edge relaxation (~120M times on a dense
    // search), so this replaced an unordered_set<uint64_t> of 64-bit chain keys.
    class TUsedChains {
    public:
        // Size to the contracted graph's chain count. Only (re)allocates+zeroes on growth,
        // so reuse across searches is cheap; the generation keeps monotonically rising.
        void EnsureSize(uint32_t numChains) {
            if (Stamp_.size() < numChains) {
                Stamp_.assign(numChains, 0);
                Gen_ = 0;
            }
        }
        void Clear() { ++Gen_; }  // O(1) reset: every prior stamp now reads as absent
        bool Has(uint32_t chainId) const {
            return chainId < Stamp_.size() && Stamp_[chainId] == Gen_;
        }
        bool Insert(uint32_t chainId) {  // true iff newly added
            if (Has(chainId)) {
                return false;
            }
            Stamp_[chainId] = Gen_;
            return true;
        }
        void Erase(uint32_t chainId) {
            if (chainId < Stamp_.size()) {
                Stamp_[chainId] = 0;  // 0 != Gen_ during use (Gen_ >= 1 after Clear)
            }
        }

    private:
        std::vector<uint64_t> Stamp_;  // chainId -> Gen_ when present (else any other value)
        uint64_t Gen_ = 0;
    };

    // One routed leg between two anchors, expanded to FULL-graph node ids (for scoring
    // and display) plus the contracted chains it crossed (for the revisit penalty).
    struct TLeg {
        bool Found = false;
        std::vector<uint32_t> FullNodes;  // full node ids, from..to inclusive
        std::vector<uint32_t> ChainIds;   // dense chain ids traversed on this leg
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
        uint32_t ChainCount() const { return Cg_.ChainCount(); }  // size for a TUsedChains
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
        TPathResult AStarResult_;                        // reused A* out-param (keeps Nodes buffer)
        mutable TIndexedMinHeap DijkstraHeap_;           // reused across all precompute Dijkstras
        uint64_t AStarCalls_ = 0;
        uint64_t DijkstraMicros_ = 0;                    // time in BuildTrees()+BuildMeters()
    };
} // namespace NMoses
