#pragma once

#include <cstdint>
#include <span>
#include <unordered_set>
#include <vector>

#include "moses/algorithms/scoring_config.h"
#include "moses/graph/graph.h"
#include "moses/util/geo.h"

namespace NMoses {
    // One edge of the contracted graph: a whole chain of degree-2 nodes from the full
    // graph collapsed into a single hop between two kept nodes. Costs are filled per
    // search (they depend on the scoring config); the geometry sub-path is kept so the
    // found route can be expanded back to the full graph for scoring/display.
    struct TContractedEdge {
        uint32_t To = 0;            // LOCAL index of the destination kept node
        float LengthMeters = 0.0f;  // total physical length of the chain
        uint64_t Key = 0;           // canonical id of the undirected chain (build-time dedup)
        uint32_t ChainId = 0;       // DENSE id of the undirected chain [0, ChainCount) — both
                                    // directed edges of a chain share it; used-set membership
        uint32_t SubStart = 0;      // offset into SubNodePool
        uint32_t SubLen = 0;        // node count in the chain (incl. both endpoints)
        double CostFirst = 0.0;     // attractiveness cost, first traversal (per search)
        double CostAgain = 0.0;     // = CostFirst * revisitEdgePenalty
    };

    // The full graph with every degree-2 "shape point" chain collapsed to one edge —
    // far fewer nodes for A* to expand, with the exact same shortest paths (a chain is
    // atomic: you either walk all of it or none). A* runs here; scoring runs on the
    // full graph after expanding the path. Node ids here are LOCAL (0..NodeCount());
    // Full()/Local() map to/from full-graph ids.
    class TContractedGraph {
    public:
        // Build the contraction of `full`. Kept nodes = every node of degree != 2,
        // plus the `extraKeep` set (POI anchor nodes, start, goal). Topology only —
        // call FillCosts before A*.
        static TContractedGraph Build(const TGraph& full, const std::unordered_set<uint32_t>& extraKeep);

        // Fill CostFirst/CostAgain for every edge under `cfg` (per search): the chain's
        // cost is the sum of its sub-edges' length / per-meter score.
        void FillCosts(const TGraph& full, const TScoringConfig& cfg, double revisitPenalty);

        // --- minimal interface used by the templated AStar ---
        size_t NodeCount() const { return EdgeOffsets.empty() ? 0 : EdgeOffsets.size() - 1; }
        std::span<const TContractedEdge> EdgesOf(uint32_t local) const {
            return std::span<const TContractedEdge>(Edges.data() + EdgeOffsets[local],
                                                    EdgeOffsets[local + 1] - EdgeOffsets[local]);
        }
        // Global index of `local`'s first edge, and edge lookup by global index — so a
        // Dijkstra can record which edge it relaxed each node with (for path rebuild).
        uint32_t EdgeBase(uint32_t local) const { return EdgeOffsets[local]; }
        const TContractedEdge& EdgeAt(uint32_t globalIndex) const { return Edges[globalIndex]; }
        const TGeoPoint& NodeLocation(uint32_t local) const { return Locations[local]; }

        // Full-id <-> local-id mapping.
        static constexpr uint32_t kInvalid = 0xFFFFFFFFu;
        bool IsKept(uint32_t fullId) const { return fullId < FullToLocal.size() && FullToLocal[fullId] != kInvalid; }
        uint32_t Local(uint32_t fullId) const { return FullToLocal[fullId]; }
        uint32_t Full(uint32_t local) const { return KeepNodes[local]; }

        // Sub-path (full node ids) of an edge, for expanding a contracted path back to
        // the full graph.
        std::span<const uint32_t> SubNodes(const TContractedEdge& e) const {
            return std::span<const uint32_t>(SubNodePool.data() + e.SubStart, e.SubLen);
        }

        size_t FullNodeCount() const { return FullToLocal.size(); }
        size_t EdgeCount() const { return Edges.size(); }
        // Number of distinct undirected chains (= max ChainId + 1). The used-chains set is
        // a dense flag array of this size.
        uint32_t ChainCount() const { return NumChains; }

    private:
        std::vector<uint32_t> KeepNodes;     // local -> full id
        std::vector<uint32_t> FullToLocal;   // full id -> local (or kInvalid)
        std::vector<TGeoPoint> Locations;    // local -> location
        std::vector<uint32_t> EdgeOffsets;   // CSR row pointers, size NodeCount()+1
        std::vector<TContractedEdge> Edges;  // CSR edges
        std::vector<uint32_t> SubNodePool;   // flat sub-paths (full node ids)
        uint32_t NumChains = 0;              // distinct undirected chains (dense ChainId range)
    };
} // namespace NMoses
