#include <gtest/gtest.h>

#include "moses/algorithms/similarity.h"
#include "moses/graph/graph.h"

using namespace NMoses;

namespace {
    // A 2x2 grid of path edges so routes can share or avoid edges.
    TGraph MakeGridGraph(std::vector<uint32_t>& ids) {
        TGraphBuilder b;
        // Nodes: 0=(0,0) 1=(0,1) 2=(0,2) 3=(1,0) 4=(1,1) 5=(1,2) ... use small coords.
        const double base = 48.70;
        std::vector<TGeoPoint> pts = {
            {base + 0.000, 2.100}, {base + 0.000, 2.101}, {base + 0.000, 2.102},
            {base + 0.001, 2.100}, {base + 0.001, 2.101}, {base + 0.001, 2.102},
        };
        for (auto& p : pts) {
            ids.push_back(b.AddNode(p));
        }
        // Horizontal edges.
        b.AddEdge(ids[0], ids[1], EWayKind::Path, {});
        b.AddEdge(ids[1], ids[2], EWayKind::Path, {});
        b.AddEdge(ids[3], ids[4], EWayKind::Path, {});
        b.AddEdge(ids[4], ids[5], EWayKind::Path, {});
        // Vertical edges.
        b.AddEdge(ids[0], ids[3], EWayKind::Path, {});
        b.AddEdge(ids[1], ids[4], EWayKind::Path, {});
        b.AddEdge(ids[2], ids[5], EWayKind::Path, {});
        return b.Build();
    }

    TEST(Similarity, IdenticalRoutesFullyOverlap) {
        std::vector<uint32_t> id;
        const TGraph g = MakeGridGraph(id);
        const std::vector<uint32_t> path{id[0], id[1], id[2]};
        EXPECT_NEAR(RouteOverlapFraction(RouteEdgeMap(path, g), RouteEdgeMap(path, g)), 1.0, 1e-9);
    }

    TEST(Similarity, DisjointRoutesDoNotOverlap) {
        std::vector<uint32_t> id;
        const TGraph g = MakeGridGraph(id);
        const std::vector<uint32_t> top{id[0], id[1], id[2]};
        const std::vector<uint32_t> bottom{id[3], id[4], id[5]};
        EXPECT_DOUBLE_EQ(RouteOverlapFraction(RouteEdgeMap(top, g), RouteEdgeMap(bottom, g)), 0.0);
    }

    TEST(Similarity, PartialOverlap) {
        std::vector<uint32_t> id;
        const TGraph g = MakeGridGraph(id);
        // Route X: 0-1-2 (two edges). Route Y: 0-1-4 (shares edge 0-1, one of two).
        const std::vector<uint32_t> x{id[0], id[1], id[2]};
        const std::vector<uint32_t> y{id[0], id[1], id[4]};
        const double frac = RouteOverlapFraction(RouteEdgeMap(x, g), RouteEdgeMap(y, g));
        EXPECT_NEAR(frac, 0.5, 1e-6) << "they share exactly one of two equal-length edges";
    }

    TEST(Similarity, SelectDistinctDropsNearDuplicates) {
        std::vector<uint32_t> id;
        const TGraph g = MakeGridGraph(id);

        auto candidate = [&](std::vector<uint32_t> nodes, double score) {
            TRouteCandidate c;
            c.Nodes = std::move(nodes);
            c.Scored.Score = score;
            return c;
        };

        std::vector<TRouteCandidate> candidates{
            candidate({id[0], id[1], id[2]}, 100.0),  // best
            candidate({id[0], id[1], id[2]}, 90.0),   // identical -> dropped
            candidate({id[3], id[4], id[5]}, 80.0),   // disjoint -> kept
        };

        const std::vector<TRouteCandidate> kept = SelectDistinctRoutes(candidates, g, 5, 0.6);
        ASSERT_EQ(kept.size(), 2u);
        EXPECT_DOUBLE_EQ(kept[0].Scored.Score, 100.0);
        EXPECT_DOUBLE_EQ(kept[1].Scored.Score, 80.0);
    }

    TEST(Similarity, RespectsMaxRoutes) {
        std::vector<uint32_t> id;
        const TGraph g = MakeGridGraph(id);
        auto candidate = [&](std::vector<uint32_t> nodes, double score) {
            TRouteCandidate c;
            c.Nodes = std::move(nodes);
            c.Scored.Score = score;
            return c;
        };
        std::vector<TRouteCandidate> candidates{
            candidate({id[0], id[1]}, 50.0),
            candidate({id[1], id[2]}, 40.0),
            candidate({id[3], id[4]}, 30.0),
        };
        EXPECT_EQ(SelectDistinctRoutes(candidates, g, 2, 0.6).size(), 2u);
    }
} // namespace
