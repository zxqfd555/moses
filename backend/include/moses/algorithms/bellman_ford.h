#pragma once

#include <cstdint>
#include <vector>

#include "moses/algorithms/dijkstra.h"  // INF_DISTANCE

namespace NMoses {
    // Reference single-source shortest paths by Bellman-Ford — O(V*E), NO heap and NO
    // heuristic, so it shares no machinery with Dijkstra/A*. Intended ONLY for tests: an
    // independent oracle to cross-check the heap-based algorithms on random graphs.
    //
    // The graph must expose NodeCount() and EdgesOf(node) (each edge with .To and a
    // Weight-compatible payload). Edge weights must be nonnegative (as for Dijkstra).
    template <typename TGraphT, typename TWeight>
    std::vector<double> BellmanFord(const TGraphT& graph, uint32_t source, const TWeight& weight) {
        const size_t n = graph.NodeCount();
        std::vector<double> dist(n, INF_DISTANCE);
        if (source >= n) {
            return dist;
        }
        dist[source] = 0.0;
        // Relax every edge up to n-1 times; stop early once a full sweep changes nothing.
        for (size_t iter = 0; iter + 1 < n; ++iter) {
            bool changed = false;
            for (uint32_t u = 0; u < n; ++u) {
                if (dist[u] == INF_DISTANCE) {
                    continue;
                }
                for (const auto& edge : graph.EdgesOf(u)) {
                    const double nd = dist[u] + weight(edge);
                    if (nd < dist[edge.To]) {
                        dist[edge.To] = nd;
                        changed = true;
                    }
                }
            }
            if (!changed) {
                break;
            }
        }
        return dist;
    }
} // namespace NMoses
