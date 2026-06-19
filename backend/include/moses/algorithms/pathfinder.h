#pragma once

#include <cstdint>
#include <vector>

#include "moses/algorithms/astar.h"      // TAStarContext, AStar, TPathResult
#include "moses/algorithms/dijkstra.h"   // TDijkstraContext, Dijkstra, INF_DISTANCE
#include "moses/graph/graph.h"
#include "moses/util/geo.h"

namespace NMoses {
    // Single-source shortest distances (in meters, by edge length) from `source` to
    // every node, via Dijkstra. Unreachable nodes get INF_DISTANCE.
    //
    // The solvers run this once from the goal to get an exact, admissible
    // lower-bound on the remaining distance from any node — the key pruning input.
    std::vector<double> ShortestDistancesFrom(const TGraph& graph, uint32_t source);

    // Convenience: shortest path by physical length (A* with a haversine heuristic).
    inline TPathResult ShortestPath(const TGraph& graph, uint32_t start, uint32_t goal) {
        const TGeoPoint goalLoc = graph.NodeLocation(goal);
        const auto edgeCost = [](uint32_t, const TGraphEdge& e) {
            return static_cast<double>(e.LengthMeters);
        };
        const auto heuristic = [&](uint32_t node) {
            return HaversineMeters(graph.NodeLocation(node), goalLoc);
        };
        TAStarScratch scratch;  // one-off call: no reuse to amortise
        TPathResult result;
        AStar(TAStarContext{graph, start, goal, edgeCost, heuristic, scratch}, result);
        return result;
    }
} // namespace NMoses
