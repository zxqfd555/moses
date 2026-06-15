#include "moses/graph/pathfinder.h"

namespace NMoses {
    std::vector<double> ShortestDistancesFrom(const TGraph& graph, uint32_t source) {
        const size_t n = graph.NodeCount();
        std::vector<double> dist(n, INF_DISTANCE);
        if (source >= n) {
            return dist;
        }

        using TItem = std::pair<double, uint32_t>;  // (distance, node)
        std::priority_queue<TItem, std::vector<TItem>, std::greater<TItem>> open;
        dist[source] = 0.0;
        open.push({0.0, source});

        while (!open.empty()) {
            const auto [d, node] = open.top();
            open.pop();
            // Skip stale entries left in the heap by an earlier relaxation.
            if (d > dist[node]) {
                continue;
            }
            for (const TGraphEdge& edge : graph.EdgesOf(node)) {
                const double nd = d + edge.LengthMeters;
                if (nd < dist[edge.To]) {
                    dist[edge.To] = nd;
                    open.push({nd, edge.To});
                }
            }
        }
        return dist;
    }
} // namespace NMoses
