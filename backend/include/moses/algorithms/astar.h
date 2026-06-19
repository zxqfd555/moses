#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

#include "moses/algorithms/dijkstra.h"       // INF_DISTANCE
#include "moses/algorithms/indexed_heap.h"  // TIndexedMinHeap

namespace NMoses {
    // Diagnostic only: count nodes expanded / edges relaxed (a stack inc per edge in the
    // hot loop). Flip to false for production to drop that overhead; the stage timers still
    // report A* wall-time either way.
    inline constexpr bool kCountAStarWork = true;

    struct TPathResult {
        bool Found = false;
        std::vector<uint32_t> Nodes;  // start .. goal inclusive
        double Cost = INF_DISTANCE;   // total cost under the supplied cost function
        double LengthMeters = 0.0;    // physical length regardless of cost function
        uint64_t Expansions = 0;      // diag: nodes popped & expanded
        uint64_t Relaxations = 0;     // diag: out-edges examined (each does a used-set lookup)
    };

    // Reusable A* working memory, so repeated runs on the same graph don't reallocate
    // and re-zero n-sized arrays each call (a real cost: a run typically touches well
    // under 1% of nodes, yet a fresh-array A* would zero all of them).
    //
    // The "reset" is generation stamping, NOT clearing: each run bumps `Gen`, and a
    // node's GScore/CameFrom/LengthSoFar count as live only if `Seen[node] == Gen`.
    // Anything left over from an earlier run carries a stale stamp and reads as +inf,
    // so we pay only for the nodes a run actually visits. `Gen` is 64-bit and can't
    // realistically wrap within a process, so `Seen` is zeroed just once at sizing.
    //
    // The open set is an INDEXED binary min-heap (TIndexedMinHeap, not std::priority_queue
    // + lazy deletion): one slot per live node with in-place decrease-key, so the heap
    // stays small and never pops a stale entry. It is part of the scratch so it, too, is
    // reused (and O(1)-reset) across runs.
    struct TAStarScratch {
        std::vector<double> GScore;
        std::vector<double> LengthSoFar;
        std::vector<uint32_t> CameFrom;
        std::vector<uint64_t> Seen;  // per-node generation stamp (GScore/CameFrom validity)
        TIndexedMinHeap Heap;        // open set, keyed by fScore
        uint64_t Gen = 0;

        // Allocate to `n` nodes on first use (and re-init if the graph size changes).
        void EnsureSize(size_t n) {
            if (GScore.size() == n) {
                return;
            }
            GScore.assign(n, 0.0);
            LengthSoFar.assign(n, 0.0);
            CameFrom.assign(n, 0);
            Seen.assign(n, 0);
            Gen = 0;
            Heap.EnsureSize(n);
        }
    };

    // Everything one A* run needs, held BY REFERENCE (same rationale as TDijkstraContext:
    // the caller owns graph + functors + scratch and keeps them alive; no pointers to
    // dangle).
    //
    //   EdgeCost(from, edge) -> nonnegative cost of traversing `edge` out of `from` (the
    //                           source is passed so callers can penalise specific edges,
    //                           e.g. ones already walked on this route)
    //   Heuristic(node)      -> admissible (never-overestimating) lower bound on the
    //                           remaining cost from `node` to Goal; return 0 to fall back
    //                           to Dijkstra
    //   Scratch              -> reusable working memory (see TAStarScratch)
    template <typename TGraphT, typename TEdgeCost, typename THeuristic>
    struct TAStarContext {
        const TGraphT& Graph;
        uint32_t Start;
        uint32_t Goal;
        const TEdgeCost& EdgeCost;
        const THeuristic& Heuristic;
        TAStarScratch& Scratch;
    };

    // Generic A* over `ctx`. Templated on the graph and functors so the hot loop stays
    // inlined; the graph must provide NodeCount() and EdgesOf(node) (each edge exposing
    // .To and .LengthMeters). The result is an OUT-param so a caller doing many searches
    // reuses its `Nodes` buffer (cleared, not reallocated) instead of a fresh vector each
    // call.
    template <typename TGraphT, typename TEdgeCost, typename THeuristic>
    void AStar(const TAStarContext<TGraphT, TEdgeCost, THeuristic>& ctx, TPathResult& result) {
        result.Found = false;
        result.Cost = INF_DISTANCE;
        result.LengthMeters = 0.0;
        result.Expansions = 0;
        result.Relaxations = 0;
        result.Nodes.clear();  // keeps capacity across calls

        const size_t n = ctx.Graph.NodeCount();
        if (ctx.Start >= n || ctx.Goal >= n) {
            return;
        }

        TAStarScratch& s = ctx.Scratch;
        s.EnsureSize(n);
        const uint64_t gen = ++s.Gen;  // O(1) "clear": stale stamps now read as +inf

        // g(node) for this run: the stored cost if stamped with the current generation,
        // otherwise +inf (i.e. "not reached yet").
        const auto gScore = [&](uint32_t v) -> double {
            return s.Seen[v] == gen ? s.GScore[v] : INF_DISTANCE;
        };

        // Open set: indexed min-heap keyed by fScore = g + h. Improving a queued node
        // decrease-keys it in place (no duplicate); a popped node later improved is simply
        // re-inserted (admissible re-expansion, same as the old lazy version).
        TIndexedMinHeap& open = s.Heap;
        open.Begin();

        s.GScore[ctx.Start] = 0.0;
        s.LengthSoFar[ctx.Start] = 0.0;
        s.Seen[ctx.Start] = gen;
        open.PushOrDecrease(ctx.Start, ctx.Heuristic(ctx.Start));

        while (!open.Empty()) {
            const uint32_t node = open.PopMin();
            if (node == ctx.Goal) {
                break;
            }
            if constexpr (kCountAStarWork) {
                ++result.Expansions;
            }
            for (const auto& edge : ctx.Graph.EdgesOf(node)) {
                if constexpr (kCountAStarWork) {
                    ++result.Relaxations;
                }
                const double tentative = gScore(node) + ctx.EdgeCost(node, edge);
                if (tentative < gScore(edge.To)) {
                    s.GScore[edge.To] = tentative;
                    s.LengthSoFar[edge.To] = s.LengthSoFar[node] + edge.LengthMeters;
                    s.CameFrom[edge.To] = node;
                    s.Seen[edge.To] = gen;
                    open.PushOrDecrease(edge.To, tentative + ctx.Heuristic(edge.To));
                }
            }
        }

        if (gScore(ctx.Goal) == INF_DISTANCE) {
            return;  // unreachable
        }

        // Reconstruct the node path goal -> start, then reverse.
        result.Found = true;
        result.Cost = s.GScore[ctx.Goal];
        result.LengthMeters = s.LengthSoFar[ctx.Goal];
        for (uint32_t cur = ctx.Goal;; cur = s.CameFrom[cur]) {
            result.Nodes.push_back(cur);
            if (cur == ctx.Start) {
                break;
            }
        }
        std::reverse(result.Nodes.begin(), result.Nodes.end());
    }
} // namespace NMoses
