#include "moses/algorithms/branch_and_bound.h"

#include <algorithm>
#include <limits>
#include <unordered_map>

#include "moses/graph/pathfinder.h"

namespace NMoses {
    namespace {
        constexpr uint32_t NO_NODE = std::numeric_limits<uint32_t>::max();

        uint64_t UndirectedKey(uint32_t a, uint32_t b) {
            const uint32_t lo = std::min(a, b);
            const uint32_t hi = std::max(a, b);
            return (static_cast<uint64_t>(lo) << 32) | hi;
        }

        // All the immutable context plus the mutable DFS state, kept in one object so
        // the recursion is a small member function rather than a big lambda.
        struct TSearch {
            const TGraph& Graph;
            const TRouteScorer& Scorer;
            TTimeBudget& Budget;
            const TBranchAndBoundParams& Params;

            uint32_t GoalNode = NO_NODE;
            TGeoPoint GoalLoc;
            double MinLength = 0.0;
            double MaxLength = 0.0;
            std::vector<double> DistToGoal;  // exact shortest distance to goal per node

            // Mutable DFS state.
            std::vector<uint32_t> Path;
            std::unordered_map<uint64_t, int> UsedEdges;  // undirected edge -> times walked
            bool Stop = false;

            TSearchResult Result;

            void Recurse(uint32_t node, uint32_t prev, double length) {
                if (Stop) {
                    return;
                }
                ++Result.NodesExplored;
                if (Result.NodesExplored % Params.BudgetCheckEvery == 0 && Budget.Expired()) {
                    Stop = true;
                    return;
                }

                // Completion: standing on the goal with an acceptable length closes
                // this branch (a loop returns to start; an A->B route reaches end).
                if (node == GoalNode && length >= MinLength && Path.size() > 1) {
                    RecordCandidate();
                    if (Result.Candidates.size() >= Params.MaxCandidates) {
                        Stop = true;
                    }
                    return;
                }

                // --- Pruning, cheapest test first ---
                const double remaining = MaxLength - length;
                if (remaining <= 0.0) {
                    return;
                }
                // (1) straight-line distance to the goal.
                if (HaversineMeters(Graph.NodeLocation(node), GoalLoc) > remaining) {
                    return;
                }
                // (2) exact graph distance to the goal (tighter, precomputed once).
                const double toGoal = DistToGoal[node];
                if (toGoal == INF_DISTANCE || toGoal > remaining) {
                    return;
                }
                if (Path.size() >= Params.MaxPathNodes) {
                    return;
                }

                // --- Order children by promise, expand the best few ---
                struct TChild {
                    uint32_t To;
                    float Length;
                    double Priority;
                };
                std::vector<TChild> children;
                children.reserve(8);
                for (const TGraphEdge& edge : Graph.EdgesOf(node)) {
                    if (edge.To == prev) {
                        continue;  // never immediately backtrack
                    }
                    double priority = Scorer.GetConfig().PerMeterScore(edge.Kind, edge.Attrs) *
                                      edge.LengthMeters;
                    // Strongly discourage re-walking ground (it scores ~nothing).
                    if (UsedEdges.find(UndirectedKey(node, edge.To)) != UsedEdges.end()) {
                        priority *= 0.02;
                    }
                    children.push_back({edge.To, edge.LengthMeters, priority});
                }
                // If the only way out was back to `prev` (dead end), allow it.
                if (children.empty() && prev != NO_NODE) {
                    if (auto e = Graph.EdgeBetween(node, prev)) {
                        children.push_back({prev, e->LengthMeters, 0.0});
                    }
                }

                std::sort(children.begin(), children.end(),
                          [](const TChild& l, const TChild& r) { return l.Priority > r.Priority; });
                if (children.size() > Params.MaxBranching) {
                    children.resize(Params.MaxBranching);
                }

                for (const TChild& child : children) {
                    const uint64_t key = UndirectedKey(node, child.To);
                    ++UsedEdges[key];
                    Path.push_back(child.To);

                    Recurse(child.To, node, length + child.Length);

                    Path.pop_back();
                    if (--UsedEdges[key] == 0) {
                        UsedEdges.erase(key);
                    }
                    if (Stop) {
                        return;
                    }
                }
            }

            void RecordCandidate() {
                TRouteCandidate cand;
                cand.Nodes = Path;
                cand.Scored = Scorer.Score(Path);
                Result.Candidates.push_back(std::move(cand));
            }
        };
    } // namespace

    TSearchResult TBranchAndBoundFinder::Find(const TRouteRequest& request, const TGraph& graph,
                                              const TRouteScorer& scorer, TTimeBudget& budget) {
        TSearchResult empty;

        // Snap the endpoints to the nearest graph nodes (within 2 km).
        auto startNode = graph.NearestNode(request.Start, 2000.0);
        if (!startNode) {
            return empty;
        }
        const uint32_t goalNode =
            request.IsLoop() ? *startNode : graph.NearestNode(*request.End, 2000.0).value_or(NO_NODE);
        if (goalNode == NO_NODE) {
            return empty;
        }

        TSearch search{graph, scorer, budget, Params};
        search.GoalNode = goalNode;
        search.GoalLoc = graph.NodeLocation(goalNode);
        search.MinLength = request.MinLengthMeters;
        search.MaxLength = request.MaxLengthMeters;
        search.DistToGoal = ShortestDistancesFrom(graph, goalNode);
        search.Path.push_back(*startNode);

        search.Recurse(*startNode, NO_NODE, 0.0);
        return std::move(search.Result);
    }
} // namespace NMoses
