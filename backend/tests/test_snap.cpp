#include <gtest/gtest.h>

#include "moses/graph/graph.h"

using namespace NMoses;

namespace {
    // A connected main path (lon 2.100 -> 2.110 at lat 48.700) plus a SEPARATE,
    // disconnected two-node fragment sitting right on top of the end point.
    struct TSplitGraph {
        TGraph Graph;
        uint32_t N0, N2, F0;  // start-of-main, end-of-main, fragment node
    };

    TSplitGraph MakeSplitGraph() {
        TGraphBuilder b;
        const uint32_t n0 = b.AddNode({48.700, 2.100});
        const uint32_t n1 = b.AddNode({48.700, 2.105});
        const uint32_t n2 = b.AddNode({48.700, 2.110});
        b.AddEdge(n0, n1, EWayKind::Path, {});
        b.AddEdge(n1, n2, EWayKind::Path, {});
        // Isolated fragment, ~at the end point but not connected to the main path.
        const uint32_t f0 = b.AddNode({48.70005, 2.11005});
        const uint32_t f1 = b.AddNode({48.70005, 2.11010});
        b.AddEdge(f0, f1, EWayKind::Path, {});
        return TSplitGraph{b.Build(), n0, n2, f0};
    }

    TEST(SnapEndpoints, AvoidsIsolatedFragmentForAToB) {
        const TSplitGraph g = MakeSplitGraph();
        // End sits exactly on the fragment (distance 0), but the fragment can't reach
        // the start. Snapping must prefer the connected main path for both ends.
        const auto snap =
            g.Graph.SnapEndpoints(TGeoPoint{48.700, 2.100}, TGeoPoint{48.70005, 2.11005}, 2000.0);
        ASSERT_TRUE(snap.Connected);
        ASSERT_TRUE(snap.StartNode.has_value());
        ASSERT_TRUE(snap.GoalNode.has_value());
        EXPECT_EQ(g.Graph.ComponentOf(*snap.StartNode), g.Graph.ComponentOf(*snap.GoalNode));
        EXPECT_NE(*snap.GoalNode, g.F0) << "must not snap the goal onto the isolated fragment";
        EXPECT_EQ(*snap.GoalNode, g.N2);
    }

    TEST(SnapEndpoints, ReportsDisconnectedWhenNoSharedComponent) {
        TGraphBuilder b;
        // Two components ~19 km apart, each beyond the other's 2 km snap radius.
        const uint32_t a0 = b.AddNode({48.700, 2.100});
        const uint32_t a1 = b.AddNode({48.700, 2.103});
        b.AddEdge(a0, a1, EWayKind::Path, {});
        const uint32_t b0 = b.AddNode({48.800, 2.300});
        const uint32_t b1 = b.AddNode({48.800, 2.303});
        b.AddEdge(b0, b1, EWayKind::Path, {});
        const TGraph g = b.Build();

        const auto snap = g.SnapEndpoints(TGeoPoint{48.700, 2.100}, TGeoPoint{48.800, 2.300}, 2000.0);
        EXPECT_TRUE(snap.StartFound);
        EXPECT_TRUE(snap.EndFound);
        EXPECT_FALSE(snap.Connected) << "endpoints in different components are not routable";
    }

    TEST(SnapEndpoints, LoopPrefersLargestNearbyComponent) {
        const TSplitGraph g = MakeSplitGraph();
        // A loop anchored near the fragment should still pick the larger main path.
        const auto snap = g.Graph.SnapEndpoints(TGeoPoint{48.70005, 2.11005}, std::nullopt, 2000.0);
        ASSERT_TRUE(snap.Connected);
        ASSERT_TRUE(snap.StartNode.has_value());
        EXPECT_EQ(snap.StartNode, snap.GoalNode) << "a loop's start and goal are the same node";
        EXPECT_EQ(g.Graph.ComponentOf(*snap.StartNode), g.Graph.ComponentOf(g.N0));
    }
} // namespace
