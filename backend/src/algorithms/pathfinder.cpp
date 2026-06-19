#include "moses/algorithms/pathfinder.h"

namespace NMoses {
    std::vector<double> ShortestDistancesFrom(const TGraph& graph, uint32_t source) {
        std::vector<double> dist(graph.NodeCount(), INF_DISTANCE);
        if (source >= graph.NodeCount()) {
            return dist;
        }
        std::vector<uint32_t> noPath;  // empty -> distance-only, no predecessor tracking
        const auto weight = [](const TGraphEdge& e) { return static_cast<double>(e.LengthMeters); };
        const auto never = [](uint32_t) { return false; };  // sweep the whole graph
        TIndexedMinHeap heap;
        Dijkstra(TDijkstraContext{graph, source, weight, never, dist, noPath, heap});
        return dist;
    }
} // namespace NMoses
