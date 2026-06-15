#include <gtest/gtest.h>

#include "moses/algorithms/poi_combination.h"
#include "moses/algorithms/scorer.h"

using namespace NMoses;

namespace {
    // A square of car-free path edges A-B-C-D-A, perimeter ~514 m, with a castle on
    // corner C.
    struct TSquare {
        TGraph Graph;
        uint32_t A, B, C, D;
        double Perimeter;
    };

    TSquare MakeSquare() {
        const TGeoPoint a{48.700, 2.100};
        const TGeoPoint b{48.700, 2.102};
        const TGeoPoint c{48.701, 2.102};
        const TGeoPoint d{48.701, 2.100};
        TGraphBuilder builder;
        const uint32_t na = builder.AddNode(a);
        const uint32_t nb = builder.AddNode(b);
        const uint32_t nc = builder.AddNode(c);
        const uint32_t nd = builder.AddNode(d);
        builder.AddEdge(na, nb, EWayKind::Path, {});
        builder.AddEdge(nb, nc, EWayKind::Path, {});
        builder.AddEdge(nc, nd, EWayKind::Path, {});
        builder.AddEdge(nd, na, EWayKind::Path, {});
        builder.AddPoi(TPoi{.Location = c, .Kind = EPoiKind::Castle, .Name = "Corner Castle"});
        const double perim = HaversineMeters(a, b) + HaversineMeters(b, c) +
                             HaversineMeters(c, d) + HaversineMeters(d, a);
        return TSquare{builder.Build(), na, nb, nc, nd, perim};
    }

    TRouteRequest LoopRequest(const TGeoPoint& start, double minLen, double maxLen) {
        TRouteRequest req;
        req.Start = start;
        req.MinLengthMeters = minLen;
        req.MaxLengthMeters = maxLen;
        return req;
    }

    TEST(PoiCombination, FindsRouteThroughCastleLoop) {
        const TSquare sq = MakeSquare();
        TScoringConfig cfg;
        TRouteScorer scorer(sq.Graph, cfg);
        TPoiCombinationFinder finder;
        TTimeBudget budget = TTimeBudget::FromSeconds(5.0);

        // Loop with a wide length window so out-and-back via the castle qualifies.
        const TRouteRequest req = LoopRequest({48.700, 2.100}, 100.0, 2000.0);
        const TSearchResult result = finder.Find(req, sq.Graph, scorer, budget);

        ASSERT_FALSE(result.Candidates.empty());
        // NodesExplored counts full candidate routes built & scored — non-zero here.
        EXPECT_GT(result.NodesExplored, 0u);
        bool anyCastle = false;
        for (const auto& c : result.Candidates) {
            if (c.Scored.PoiScore > 0.0) {
                anyCastle = true;
            }
            EXPECT_LE(c.Scored.LengthMeters, req.MaxLengthMeters);
        }
        EXPECT_TRUE(anyCastle) << "at least one candidate should visit the castle";
    }

    TEST(PoiCombination, PointToPointDirectPath) {
        const TSquare sq = MakeSquare();
        TScoringConfig cfg;
        TRouteScorer scorer(sq.Graph, cfg);
        TPoiCombinationFinder finder;
        TTimeBudget budget = TTimeBudget::FromSeconds(5.0);

        TRouteRequest req;
        req.Start = {48.700, 2.100};   // A
        req.End = TGeoPoint{48.701, 2.102};  // C (diagonally opposite)
        req.MinLengthMeters = 50.0;
        req.MaxLengthMeters = 2000.0;

        const TSearchResult result = finder.Find(req, sq.Graph, scorer, budget);
        ASSERT_FALSE(result.Candidates.empty());
        // Every candidate should run from A to C.
        for (const auto& c : result.Candidates) {
            EXPECT_EQ(c.Nodes.front(), sq.A);
            EXPECT_EQ(c.Nodes.back(), sq.C);
        }
    }

    TEST(PathFinderFactory, AlwaysReturnsTheSolver) {
        // Only one solver exists now; the factory yields it for any name and never
        // returns nullptr.
        EXPECT_NE(CreatePathFinder("poi_combination"), nullptr);
        EXPECT_NE(CreatePathFinder("does_not_exist"), nullptr);
        EXPECT_NE(CreatePathFinder(""), nullptr);
    }
} // namespace
