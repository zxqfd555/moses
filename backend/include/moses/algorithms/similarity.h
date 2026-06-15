#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "moses/algorithms/path_finder.h"
#include "moses/graph/graph.h"

namespace NMoses {
    // Undirected edge -> length map describing a route's geometry. Two routes that
    // reuse the same graph edges will share keys here.
    using TRouteEdgeMap = std::unordered_map<uint64_t, double>;

    // Build the edge map (and total length) for a node path.
    TRouteEdgeMap RouteEdgeMap(const std::vector<uint32_t>& nodePath, const TGraph& graph);

    // Fraction of the shorter route's length that is shared with the other route,
    // in [0, 1]. 1 means one route's edges are a subset of the other's.
    double RouteOverlapFraction(const TRouteEdgeMap& a, const TRouteEdgeMap& b);

    // Pick up to `maxRoutes` candidates, best score first, keeping a candidate only
    // if it overlaps every already-kept route by less than `maxOverlap` (default
    // 0.6, i.e. each kept route differs from the others by at least 40%).
    std::vector<TRouteCandidate> SelectDistinctRoutes(std::vector<TRouteCandidate> candidates,
                                                      const TGraph& graph, size_t maxRoutes = 5,
                                                      double maxOverlap = 0.6);
} // namespace NMoses
