#pragma once

#include <cstdint>
#include <limits>
#include <vector>

#include "moses/algorithms/indexed_heap.h"  // TIndexedMinHeap

namespace NMoses {
    inline constexpr double INF_DISTANCE = std::numeric_limits<double>::infinity();

    // Everything one Dijkstra run needs, held BY REFERENCE. The caller owns the graph,
    // the functors and the output buffers and keeps them alive for the duration of the
    // call. Deliberately NO pointers: a dangling pointer here would be a silent stomp
    // over freed memory, whereas a reference must bind to a live object at the call site.
    //
    //   Weight(edge)     -> nonnegative weight of traversing `edge` (length, cost, ...)
    //   StopAfter(node)  -> true once settling `node` means we may stop early (e.g. all
    //                       targets reached); return constant false to sweep the graph
    //   Dist             -> OUTPUT, caller pre-sizes to NodeCount() and fills with INF;
    //                       Dist[Source] is set to 0 here
    //   CameFrom         -> OUTPUT predecessor (local) node per settled node; pass an
    //                       EMPTY vector to skip path tracking (distance-only runs)
    //   Heap             -> reusable open set (TIndexedMinHeap); caller owns it so repeated
    //                       runs on the same graph reuse its storage. Begin()-reset here.
    template <typename TGraphT, typename TWeight, typename TStop>
    struct TDijkstraContext {
        const TGraphT& Graph;
        uint32_t Source;
        const TWeight& Weight;
        const TStop& StopAfter;
        std::vector<double>& Dist;
        std::vector<uint32_t>& CameFrom;
        TIndexedMinHeap& Heap;
    };

    // Dijkstra over `ctx` on an indexed binary min-heap (decrease-key, no stale entries).
    // Single-source shortest paths by Weight, with optional early stop and optional
    // predecessor recording. The graph must expose NodeCount() and EdgesOf(node) (each
    // edge with .To and a Weight-compatible payload).
    template <typename TGraphT, typename TWeight, typename TStop>
    void Dijkstra(const TDijkstraContext<TGraphT, TWeight, TStop>& ctx) {
        const bool trackPath = !ctx.CameFrom.empty();
        TIndexedMinHeap& open = ctx.Heap;
        open.EnsureSize(ctx.Graph.NodeCount());
        open.Begin();

        ctx.Dist[ctx.Source] = 0.0;
        open.PushOrDecrease(ctx.Source, 0.0);

        while (!open.Empty()) {
            const uint32_t u = open.PopMin();
            if (ctx.StopAfter(u)) {
                break;  // caller has everything it needs
            }
            const double du = ctx.Dist[u];
            for (const auto& edge : ctx.Graph.EdgesOf(u)) {
                const double nd = du + ctx.Weight(edge);
                if (nd < ctx.Dist[edge.To]) {
                    ctx.Dist[edge.To] = nd;
                    if (trackPath) {
                        ctx.CameFrom[edge.To] = u;
                    }
                    open.PushOrDecrease(edge.To, nd);
                }
            }
        }
    }
} // namespace NMoses
