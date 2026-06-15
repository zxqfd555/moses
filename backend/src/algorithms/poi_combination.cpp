#include "moses/algorithms/poi_combination.h"

#include <algorithm>
#include <limits>
#include <unordered_map>
#include <unordered_set>

#include "moses/graph/pathfinder.h"

namespace NMoses {
    namespace {
        uint64_t PairKey(uint32_t a, uint32_t b) {
            return (static_cast<uint64_t>(a) << 32) | b;
        }

        // Attractiveness-weighted shortest path between two graph nodes. Cost of an
        // edge = length / perMeterScore, so high-scoring (forest, waterside) edges
        // are "fast" and preferred. The heuristic divides the straight-line distance
        // by the maximum per-meter score, which never overestimates the true cost.
        TPathResult AttractivePath(const TGraph& graph, uint32_t from, uint32_t to,
                                   const TScoringConfig& cfg) {
            const TGeoPoint toLoc = graph.NodeLocation(to);
            const double maxPerMeter = std::max(0.001, cfg.MaxPerMeterScore());
            return AStar(
                graph, from, to,
                [&](const TGraphEdge& e) {
                    const double perMeter = std::max(0.001, cfg.PerMeterScore(e.Kind, e.Attrs));
                    return static_cast<double>(e.LengthMeters) / perMeter;
                },
                [&](uint32_t node) {
                    return HaversineMeters(graph.NodeLocation(node), toLoc) / maxPerMeter;
                });
        }
    } // namespace

    TSearchResult TPoiCombinationFinder::Find(const TRouteRequest& request, const TGraph& graph,
                                              const TRouteScorer& scorer, TTimeBudget& budget) {
        TSearchResult result;

        // Snap endpoints to routable nodes that share a connected component (so the
        // direct start->goal path actually exists — no snapping onto dead fragments).
        const TGraph::TEndpointSnap snap = graph.SnapEndpoints(request.Start, request.End, 2000.0);
        if (!snap.Connected) {
            return result;
        }
        const uint32_t startNode = *snap.StartNode;
        const uint32_t goalNode = *snap.GoalNode;

        const TScoringConfig& cfg = scorer.GetConfig();

        // --- Pick candidate POI stops: the highest-value POIs reachable in budget,
        // each mapped to its nearest graph node. ---
        struct TStop {
            uint32_t Node;
            TGeoPoint Loc;
            double Bonus;
        };
        std::vector<TStop> stops;
        for (const TPoi& poi : graph.Pois()) {
            // A POI cannot belong to a route if even the straight line
            // start -> poi -> goal already exceeds the maximum length.
            const double detour = HaversineMeters(request.Start, poi.Location) +
                                  HaversineMeters(poi.Location, graph.NodeLocation(goalNode));
            if (detour > request.MaxLengthMeters) {
                continue;
            }
            // Only consider a POI a stop if the path can pass within the SCORING
            // radius of it (a node that close exists). Otherwise the detour would
            // earn no bonus — a pointless out-and-back to a spot we never reach.
            auto node = graph.NearestNode(poi.Location, cfg.PoiVisitRadiusMeters);
            if (!node) {
                continue;
            }
            stops.push_back({*node, poi.Location, poi.OverrideBonus.value_or(cfg.PoiBonus(poi.Kind))});
        }
        // Keep only the most valuable candidates so the enumeration stays small.
        std::sort(stops.begin(), stops.end(),
                  [](const TStop& l, const TStop& r) { return l.Bonus > r.Bonus; });
        if (stops.size() > Params.MaxCandidatePois) {
            stops.resize(Params.MaxCandidatePois);
        }

        // Cache of leg routes between node pairs (reused across orderings).
        std::unordered_map<uint64_t, TPathResult> legCache;
        auto leg = [&](uint32_t a, uint32_t b) -> const TPathResult& {
            const uint64_t key = PairKey(a, b);
            auto it = legCache.find(key);
            if (it == legCache.end()) {
                it = legCache.emplace(key, AttractivePath(graph, a, b, cfg)).first;
            }
            return it->second;
        };

        bool stop = false;
        uint64_t tried = 0;

        // Build a route's node path from an ordered list of stop nodes, chaining the
        // attractiveness-weighted legs. Returns empty if any leg is unreachable.
        auto buildPath = [&](const std::vector<uint32_t>& orderedStops) -> std::vector<uint32_t> {
            std::vector<uint32_t> sequence;
            sequence.push_back(startNode);
            sequence.insert(sequence.end(), orderedStops.begin(), orderedStops.end());
            sequence.push_back(goalNode);

            std::vector<uint32_t> fullPath;
            fullPath.push_back(startNode);
            for (size_t i = 0; i + 1 < sequence.size(); ++i) {
                if (sequence[i] == sequence[i + 1]) {
                    continue;  // degenerate leg
                }
                const TPathResult& l = leg(sequence[i], sequence[i + 1]);
                if (!l.Found) {
                    return {};  // a leg is unreachable -> drop this ordering
                }
                for (size_t k = 1; k < l.Nodes.size(); ++k) {
                    fullPath.push_back(l.Nodes[k]);  // skip the first node (already added)
                }
            }
            return fullPath;
        };

        // Shortest distance (m) from a point to a node-path polyline.
        auto distToPath = [&](const TGeoPoint& p, const std::vector<uint32_t>& path) {
            double best = std::numeric_limits<double>::infinity();
            for (size_t i = 0; i + 1 < path.size(); ++i) {
                best = std::min(best, PointToSegmentMeters(p, graph.NodeLocation(path[i]),
                                                           graph.NodeLocation(path[i + 1])));
                if (best <= 100.0) {
                    break;
                }
            }
            return best;
        };

        // Greedy enrichment: once a valid route exists, fold in nearby POIs we did
        // NOT pick as anchors (within 100 m of the route, positive value) by routing
        // through them, keeping each insertion only if it raises the score and still
        // fits the maximum length. The route can end up worth more this way.
        constexpr double ENRICH_RADIUS_M = 100.0;
        auto enrich = [&](std::vector<uint32_t> orderedStops, std::vector<uint32_t> bestPath,
                          TScoredRoute bestScored) {
            std::unordered_set<uint32_t> used(orderedStops.begin(), orderedStops.end());

            std::vector<const TStop*> extras;
            for (const TStop& s : stops) {
                if (s.Bonus <= 0.0 || used.count(s.Node)) {
                    continue;
                }
                if (distToPath(s.Loc, bestPath) <= ENRICH_RADIUS_M) {
                    extras.push_back(&s);
                }
            }
            std::sort(extras.begin(), extras.end(),
                      [](const TStop* a, const TStop* b) { return a->Bonus > b->Bonus; });

            for (const TStop* e : extras) {
                if (budget.Expired()) {
                    break;
                }
                // Try inserting this POI at each gap; keep the best improving spot.
                std::vector<uint32_t> bestStops, bestTrialPath;
                TScoredRoute bestTrialScored = bestScored;
                bool improved = false;
                for (size_t pos = 0; pos <= orderedStops.size(); ++pos) {
                    std::vector<uint32_t> trial = orderedStops;
                    trial.insert(trial.begin() + static_cast<long>(pos), e->Node);
                    std::vector<uint32_t> p = buildPath(trial);
                    if (p.size() < 2) {
                        continue;
                    }
                    ++result.NodesExplored;  // a full candidate route we built & scored
                    TScoredRoute sc = scorer.Score(p);
                    if (sc.LengthMeters > request.MaxLengthMeters) {
                        continue;
                    }
                    if (sc.Score > bestTrialScored.Score) {
                        bestTrialScored = std::move(sc);
                        bestTrialPath = std::move(p);
                        bestStops = std::move(trial);
                        improved = true;
                    }
                }
                if (improved) {
                    orderedStops = std::move(bestStops);
                    bestPath = std::move(bestTrialPath);
                    bestScored = std::move(bestTrialScored);
                    used.insert(e->Node);
                }
            }
            return std::make_pair(std::move(bestPath), std::move(bestScored));
        };

        // Build a route for an ordered stop list, and if it fits the length window,
        // enrich it and record it.
        auto evaluate = [&](const std::vector<uint32_t>& orderedStops) {
            std::vector<uint32_t> fullPath = buildPath(orderedStops);
            if (fullPath.size() < 2) {
                return;
            }
            ++result.NodesExplored;  // a full candidate route we built & scored
            TScoredRoute scored = scorer.Score(fullPath);
            if (scored.LengthMeters < request.MinLengthMeters ||
                scored.LengthMeters > request.MaxLengthMeters) {
                return;
            }
            auto [path, finalScored] = enrich(orderedStops, std::move(fullPath), std::move(scored));
            result.Candidates.push_back(TRouteCandidate{std::move(path), std::move(finalScored)});
        };

        // Enumerate subsets (by bitmask) and, for each, all orderings.
        const size_t n = stops.size();
        for (uint32_t mask = 0; mask < (1u << n) && !stop; ++mask) {
            if (__builtin_popcount(mask) > static_cast<int>(Params.MaxStops)) {
                continue;
            }
            std::vector<uint32_t> subset;        // node ids
            std::vector<TGeoPoint> subsetLocs;   // for the straight-line prune
            for (size_t i = 0; i < n; ++i) {
                if (mask & (1u << i)) {
                    subset.push_back(stops[i].Node);
                    subsetLocs.push_back(stops[i].Loc);
                }
            }

            // Order the subset; try every permutation.
            std::vector<size_t> order(subset.size());
            for (size_t i = 0; i < order.size(); ++i) {
                order[i] = i;
            }
            do {
                if (++tried % Params.BudgetCheckEvery == 0 && budget.Expired()) {
                    stop = true;
                    break;
                }

                // Cheap straight-line prune: start -> stops... -> goal.
                double straight = 0.0;
                TGeoPoint prevLoc = request.Start;
                for (size_t idx : order) {
                    straight += HaversineMeters(prevLoc, subsetLocs[idx]);
                    prevLoc = subsetLocs[idx];
                }
                straight += HaversineMeters(prevLoc, graph.NodeLocation(goalNode));
                if (straight > request.MaxLengthMeters) {
                    continue;
                }

                std::vector<uint32_t> orderedStops;
                orderedStops.reserve(order.size());
                for (size_t idx : order) {
                    orderedStops.push_back(subset[idx]);
                }
                evaluate(orderedStops);
            } while (!stop && std::next_permutation(order.begin(), order.end()));
        }

        return result;
    }
} // namespace NMoses
