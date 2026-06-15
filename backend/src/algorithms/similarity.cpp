#include "moses/algorithms/similarity.h"

#include <algorithm>

namespace NMoses {
    namespace {
        // Order-independent key for an undirected edge between two node indices.
        uint64_t EdgeKey(uint32_t a, uint32_t b) {
            const uint32_t lo = std::min(a, b);
            const uint32_t hi = std::max(a, b);
            return (static_cast<uint64_t>(lo) << 32) | hi;
        }
    } // namespace

    TRouteEdgeMap RouteEdgeMap(const std::vector<uint32_t>& nodePath, const TGraph& graph) {
        TRouteEdgeMap map;
        for (size_t i = 0; i + 1 < nodePath.size(); ++i) {
            const uint32_t a = nodePath[i];
            const uint32_t b = nodePath[i + 1];
            double length = 0.0;
            if (auto edge = graph.EdgeBetween(a, b)) {
                length = edge->LengthMeters;
            } else {
                length = HaversineMeters(graph.NodeLocation(a), graph.NodeLocation(b));
            }
            // A segment walked twice still counts once toward the geometry footprint.
            map[EdgeKey(a, b)] = length;
        }
        return map;
    }

    double RouteOverlapFraction(const TRouteEdgeMap& a, const TRouteEdgeMap& b) {
        if (a.empty() || b.empty()) {
            return 0.0;
        }
        double totalA = 0.0;
        for (const auto& [key, len] : a) {
            totalA += len;
        }
        double totalB = 0.0;
        for (const auto& [key, len] : b) {
            totalB += len;
        }

        // Sum the lengths of edges present in both, iterating the smaller map.
        const TRouteEdgeMap& small = a.size() <= b.size() ? a : b;
        const TRouteEdgeMap& large = a.size() <= b.size() ? b : a;
        double shared = 0.0;
        for (const auto& [key, len] : small) {
            if (large.find(key) != large.end()) {
                shared += len;
            }
        }

        const double denom = std::min(totalA, totalB);
        return denom > 0.0 ? shared / denom : 0.0;
    }

    std::vector<TRouteCandidate> SelectDistinctRoutes(std::vector<TRouteCandidate> candidates,
                                                      const TGraph& graph, size_t maxRoutes,
                                                      double maxOverlap) {
        // Best score first.
        std::sort(candidates.begin(), candidates.end(),
                  [](const TRouteCandidate& l, const TRouteCandidate& r) {
                      return l.Scored.Score > r.Scored.Score;
                  });

        std::vector<TRouteCandidate> kept;
        std::vector<TRouteEdgeMap> keptMaps;

        for (auto& cand : candidates) {
            if (kept.size() >= maxRoutes) {
                break;
            }
            TRouteEdgeMap map = RouteEdgeMap(cand.Nodes, graph);

            // Reject if it looks too much like any route we already kept.
            bool distinct = true;
            for (const TRouteEdgeMap& other : keptMaps) {
                if (RouteOverlapFraction(map, other) >= maxOverlap) {
                    distinct = false;
                    break;
                }
            }
            if (distinct) {
                keptMaps.push_back(std::move(map));
                kept.push_back(std::move(cand));
            }
        }
        return kept;
    }
} // namespace NMoses
