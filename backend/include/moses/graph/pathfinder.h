#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <queue>
#include <utility>
#include <vector>

#include "moses/graph/graph.h"
#include "moses/util/geo.h"

namespace NMoses {
    inline constexpr double INF_DISTANCE = std::numeric_limits<double>::infinity();

    // Single-source shortest distances (in meters, by edge length) from `source` to
    // every node, via Dijkstra. Unreachable nodes get INF_DISTANCE.
    //
    // The solvers run this once from the goal to get an exact, admissible
    // lower-bound on the remaining distance from any node — the key pruning input.
    std::vector<double> ShortestDistancesFrom(const TGraph& graph, uint32_t source);

    struct TPathResult {
        bool Found = false;
        std::vector<uint32_t> Nodes;  // start .. goal inclusive
        double Cost = INF_DISTANCE;   // total cost under the supplied cost function
        double LengthMeters = 0.0;    // physical length regardless of cost function
    };

    // Generic A* over the graph.
    //
    // `edgeCost(edge)` returns the nonnegative cost of traversing an edge.
    // `heuristic(node)` returns an admissible (never-overestimating) lower bound on
    // the remaining cost from `node` to `goal`; return 0 to fall back to Dijkstra.
    //
    // Templated on the functors so the hot loop stays inlined.
    template <typename TEdgeCost, typename THeuristic>
    TPathResult AStar(const TGraph& graph, uint32_t start, uint32_t goal,
                      TEdgeCost&& edgeCost, THeuristic&& heuristic) {
        const size_t n = graph.NodeCount();
        TPathResult result;
        if (start >= n || goal >= n) {
            return result;
        }

        std::vector<double> gScore(n, INF_DISTANCE);
        std::vector<double> lengthSoFar(n, 0.0);
        std::vector<uint32_t> cameFrom(n, std::numeric_limits<uint32_t>::max());

        // Min-heap of (fScore, node).
        using TItem = std::pair<double, uint32_t>;
        std::priority_queue<TItem, std::vector<TItem>, std::greater<TItem>> open;

        gScore[start] = 0.0;
        open.push({heuristic(start), start});

        while (!open.empty()) {
            const auto [f, node] = open.top();
            open.pop();
            // Stale heap entry (we already found a cheaper way here).
            if (f > gScore[node] + heuristic(node) + 1e-9) {
                continue;
            }
            if (node == goal) {
                break;
            }
            for (const TGraphEdge& edge : graph.EdgesOf(node)) {
                const double tentative = gScore[node] + edgeCost(edge);
                if (tentative < gScore[edge.To]) {
                    gScore[edge.To] = tentative;
                    lengthSoFar[edge.To] = lengthSoFar[node] + edge.LengthMeters;
                    cameFrom[edge.To] = node;
                    open.push({tentative + heuristic(edge.To), edge.To});
                }
            }
        }

        if (gScore[goal] == INF_DISTANCE) {
            return result;  // unreachable
        }

        // Reconstruct the node path goal -> start, then reverse.
        result.Found = true;
        result.Cost = gScore[goal];
        result.LengthMeters = lengthSoFar[goal];
        for (uint32_t cur = goal;; cur = cameFrom[cur]) {
            result.Nodes.push_back(cur);
            if (cur == start) {
                break;
            }
        }
        std::reverse(result.Nodes.begin(), result.Nodes.end());
        return result;
    }

    // Convenience: shortest path by physical length (A* with a haversine heuristic).
    inline TPathResult ShortestPath(const TGraph& graph, uint32_t start, uint32_t goal) {
        const TGeoPoint goalLoc = graph.NodeLocation(goal);
        return AStar(
            graph, start, goal,
            [](const TGraphEdge& e) { return static_cast<double>(e.LengthMeters); },
            [&](uint32_t node) { return HaversineMeters(graph.NodeLocation(node), goalLoc); });
    }
} // namespace NMoses
