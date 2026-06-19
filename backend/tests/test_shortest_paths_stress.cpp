#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <vector>

#include "moses/algorithms/astar.h"
#include "moses/algorithms/bellman_ford.h"
#include "moses/algorithms/dijkstra.h"
#include "moses/algorithms/indexed_heap.h"

// Randomised cross-checks of the heap-based shortest-path algorithms (Dijkstra, A*)
// against an independent Bellman-Ford oracle. Bellman-Ford shares NO machinery with them
// (no heap, no heuristic), so agreement is strong evidence the heap/decrease-key logic is
// correct. 5000 random graphs of 20 vertices / 200 edges each, per the agreed protocol.
namespace NMoses {
    namespace {
        struct TStressEdge {
            uint32_t To = 0;
            double LengthMeters = 0.0;  // edge weight (A* also accumulates it as path length)
        };

        struct TStressGraph {
            std::vector<std::vector<TStressEdge>> Adj;
            size_t NodeCount() const { return Adj.size(); }
            const std::vector<TStressEdge>& EdgesOf(uint32_t u) const { return Adj[u]; }
        };

        constexpr int kVertices = 20;
        constexpr int kEdges = 200;
        constexpr int kIterations = 5000;

        double EdgeWeight(const TStressEdge& e) { return e.LengthMeters; }
    } // namespace

    // Dijkstra (indexed-heap, under test) must agree with Bellman-Ford on the distance to
    // every node, on random DIRECTED graphs with nonnegative integer weights. Integer
    // weights summed as doubles stay exact (< 2^53), so equality is bit-exact; INF (a node
    // unreachable from the source) must also match on both sides.
    TEST(ShortestPathStress, DijkstraMatchesBellmanFord) {
        std::mt19937 rng(0x9E3779B9u);
        std::uniform_int_distribution<uint32_t> pickNode(0, kVertices - 1);
        std::uniform_int_distribution<int> pickWeight(0, 100);
        TIndexedMinHeap heap;

        for (int it = 0; it < kIterations; ++it) {
            TStressGraph g;
            g.Adj.assign(kVertices, {});
            for (int e = 0; e < kEdges; ++e) {
                const uint32_t a = pickNode(rng);
                const uint32_t b = pickNode(rng);
                if (a == b) {
                    continue;  // drop self-loops (zero/positive weight, irrelevant)
                }
                g.Adj[a].push_back({b, static_cast<double>(pickWeight(rng))});
            }
            const uint32_t source = pickNode(rng);

            std::vector<double> dist(kVertices, INF_DISTANCE);
            std::vector<uint32_t> noPath;
            const auto never = [](uint32_t) { return false; };
            Dijkstra(TDijkstraContext{g, source, EdgeWeight, never, dist, noPath, heap});

            const std::vector<double> ref = BellmanFord(g, source, EdgeWeight);

            for (int v = 0; v < kVertices; ++v) {
                ASSERT_EQ(dist[v], ref[v])
                    << "iter=" << it << " source=" << source << " node=" << v;
            }
        }
    }

    // A* (indexed-heap, under test) must find a path of the same cost as Bellman-Ford.
    // Setup per the agreed protocol, with one correction: vertices get random INTEGER 2D
    // coordinates and the edge weight / A* heuristic are the L1 (Manhattan) distance, NOT
    // the squared Euclidean distance. Squared Euclidean is not a metric (no triangle
    // inequality), so the straight-line value can EXCEED the true path cost -> an
    // inadmissible heuristic -> a correct A* could return a non-optimal path and the test
    // would fail spuriously. L1 keeps everything in exact integers AND is admissible and
    // consistent (|u-g|_1 <= |u-v|_1 + |v-g|_1), a genuine goal-directed potential.
    TEST(ShortestPathStress, AStarMatchesBellmanFord) {
        std::mt19937 rng(0xB5297A4Du);
        std::uniform_int_distribution<int> pickCoord(0, 1000);
        std::uniform_int_distribution<uint32_t> pickNode(0, kVertices - 1);
        TAStarScratch scratch;

        for (int it = 0; it < kIterations; ++it) {
            std::array<std::array<int, 2>, kVertices> pos;
            for (auto& p : pos) {
                p = {pickCoord(rng), pickCoord(rng)};
            }
            const auto l1 = [&](uint32_t a, uint32_t b) {
                return static_cast<double>(std::abs(pos[a][0] - pos[b][0]) +
                                           std::abs(pos[a][1] - pos[b][1]));
            };

            // Build an UNDIRECTED graph (both directions per edge) so "same connected
            // component" means mutual reachability; track components with union-find.
            TStressGraph g;
            g.Adj.assign(kVertices, {});
            std::array<int, kVertices> parent;
            for (int i = 0; i < kVertices; ++i) {
                parent[i] = i;
            }
            const auto find = [&](int x) {
                while (parent[x] != x) {
                    parent[x] = parent[parent[x]];  // path halving
                    x = parent[x];
                }
                return x;
            };
            for (int e = 0; e < kEdges; ++e) {
                const uint32_t a = pickNode(rng);
                const uint32_t b = pickNode(rng);
                if (a == b) {
                    continue;
                }
                const double wt = l1(a, b);
                g.Adj[a].push_back({b, wt});
                g.Adj[b].push_back({a, wt});
                parent[find(a)] = find(b);
            }

            // Pick start, then a distinct goal inside its component (skip if isolated).
            const uint32_t start = pickNode(rng);
            std::vector<uint32_t> sameComponent;
            for (uint32_t v = 0; v < kVertices; ++v) {
                if (v != start && find(static_cast<int>(v)) == find(static_cast<int>(start))) {
                    sameComponent.push_back(v);
                }
            }
            if (sameComponent.empty()) {
                continue;  // start is isolated this round; nothing to route to
            }
            const uint32_t goal =
                sameComponent[std::uniform_int_distribution<size_t>(0, sameComponent.size() - 1)(rng)];

            const auto edgeCost = [](uint32_t, const TStressEdge& e) { return e.LengthMeters; };
            const auto heuristic = [&](uint32_t u) { return l1(u, goal); };
            TPathResult r;
            AStar(TAStarContext{g, start, goal, edgeCost, heuristic, scratch}, r);

            const std::vector<double> ref = BellmanFord(g, start, EdgeWeight);

            ASSERT_TRUE(r.Found) << "iter=" << it << " start=" << start << " goal=" << goal;
            ASSERT_EQ(r.Cost, ref[goal])
                << "iter=" << it << " start=" << start << " goal=" << goal;
        }
    }
} // namespace NMoses
