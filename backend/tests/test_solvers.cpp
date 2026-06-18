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

    // A graph where the two highest-bonus POIs (castles) sit in a tight cluster by
    // the start, and a lower-bonus POI (a church) sits ~3 km away. With the bonus cap
    // at 2, pass 1 picks both castles; only the spatial-spread pass can bring in the
    // far church — and only when the spread threshold lets it.
    struct TSpreadGraph {
        TGraph Graph;
        uint32_t Start, Far;
    };

    TSpreadGraph MakeSpreadGraph() {
        const TGeoPoint s{48.700, 2.100};
        const TGeoPoint k1{48.7005, 2.100};   // castle, ~56 m N of start
        const TGeoPoint k2{48.700, 2.1007};   // castle, ~51 m E of start
        const TGeoPoint f{48.727, 2.100};     // church, ~3 km N of start
        TGraphBuilder builder;
        const uint32_t ns = builder.AddNode(s);
        const uint32_t nk1 = builder.AddNode(k1);
        const uint32_t nk2 = builder.AddNode(k2);
        const uint32_t nf = builder.AddNode(f);
        builder.AddEdge(ns, nk1, EWayKind::Path, {});
        builder.AddEdge(ns, nk2, EWayKind::Path, {});
        builder.AddEdge(ns, nf, EWayKind::Path, {});
        builder.AddPoi(TPoi{.Location = k1, .Kind = EPoiKind::Castle, .Name = "Castle One"});
        builder.AddPoi(TPoi{.Location = k2, .Kind = EPoiKind::Castle, .Name = "Castle Two"});
        builder.AddPoi(TPoi{.Location = f, .Kind = EPoiKind::Church, .Name = "Far Church"});
        return TSpreadGraph{builder.Build(), ns, nf};
    }

    // Does any candidate route reach the far node?
    bool AnyCandidateReaches(const TSearchResult& result, uint32_t node) {
        for (const auto& c : result.Candidates) {
            for (uint32_t n : c.Nodes) {
                if (n == node) {
                    return true;
                }
            }
        }
        return false;
    }

    TEST(PoiCombination, SpreadPassReachesFarCluster) {
        const TSpreadGraph sg = MakeSpreadGraph();

        TPoiCombinationParams params;
        params.MaxCandidatePois = 2;  // pass 1 fills up with the two clustered castles
        TPoiCombinationFinder finder(params);

        // Loop wide enough that the ~6 km out-and-back to the far church qualifies.
        const TRouteRequest req = LoopRequest({48.700, 2.100}, 50.0, 8000.0);

        // Spread OFF: an unreachably large threshold means the second pass adds
        // nothing, so the far church never becomes an anchor and no route reaches it.
        {
            TScoringConfig cfg;
            cfg.SolverCandidateSpreadMeters = 1e9;
            TRouteScorer scorer(sg.Graph, cfg);
            TTimeBudget budget = TTimeBudget::FromSeconds(5.0);
            const TSearchResult result = finder.Find(req, sg.Graph, scorer, budget);
            EXPECT_FALSE(AnyCandidateReaches(result, sg.Far))
                << "without spread the far church should never be an anchor";
        }

        // Spread ON (2 km): the church is >2 km from both castles, so the spread pass
        // adds it as a candidate and the solver builds a route that visits it.
        {
            TScoringConfig cfg;
            cfg.SolverCandidateSpreadMeters = 2000.0;
            TRouteScorer scorer(sg.Graph, cfg);
            TTimeBudget budget = TTimeBudget::FromSeconds(5.0);
            const TSearchResult result = finder.Find(req, sg.Graph, scorer, budget);
            EXPECT_TRUE(AnyCandidateReaches(result, sg.Far))
                << "the spread pass should let a route reach the far church";
        }
    }

    // Two distinct routes between the start S and a POI P: a short top path S-T-P and
    // a longer bottom path S-U-P. A loop S->P->S should go out the top and, thanks to
    // the revisit penalty, come BACK along the bottom (visiting U) rather than
    // retracing the top.
    struct TTwoWayGraph {
        TGraph Graph;
        uint32_t S, T, U, P;
    };

    TTwoWayGraph MakeTwoWayGraph() {
        const TGeoPoint s{48.7000, 2.1000};
        const TGeoPoint t{48.7000, 2.1010};   // top mid (~73 m E of S)
        const TGeoPoint p{48.7000, 2.1020};   // POI (~146 m E of S); top S-T-P ~147 m
        const TGeoPoint u{48.6992, 2.1010};   // bottom mid (south); bottom S-U-P ~230 m
        TGraphBuilder b;
        const uint32_t ns = b.AddNode(s);
        const uint32_t nt = b.AddNode(t);
        const uint32_t np = b.AddNode(p);
        const uint32_t nu = b.AddNode(u);
        b.AddEdge(ns, nt, EWayKind::Path, {});
        b.AddEdge(nt, np, EWayKind::Path, {});
        b.AddEdge(ns, nu, EWayKind::Path, {});
        b.AddEdge(nu, np, EWayKind::Path, {});
        b.AddPoi(TPoi{.Location = p, .Kind = EPoiKind::Belvedere, .Name = "View"});
        return TTwoWayGraph{b.Build(), ns, nt, nu, np};
    }

    TEST(PoiCombination, RevisitPenaltyTurnsOutAndBackIntoLoop) {
        const TTwoWayGraph g = MakeTwoWayGraph();
        const TRouteRequest req = LoopRequest({48.7000, 2.1000}, 100.0, 1000.0);
        TPoiCombinationFinder finder;

        // Penalty ON (default 10): out via the short top, back via the bottom -> the
        // route visits both T and U (a real loop, no edge retraced).
        {
            TScoringConfig cfg;  // RevisitEdgePenalty defaults to 10
            TRouteScorer scorer(g.Graph, cfg);
            TTimeBudget budget = TTimeBudget::FromSeconds(5.0);
            const TSearchResult result = finder.Find(req, g.Graph, scorer, budget);
            EXPECT_TRUE(AnyCandidateReaches(result, g.T)) << "out along the top";
            EXPECT_TRUE(AnyCandidateReaches(result, g.U)) << "back along the bottom -> a loop";
        }

        // Penalty OFF (1): the cheaper top path is taken both ways -> an out-and-back
        // that never touches the bottom node U.
        {
            TScoringConfig cfg;
            cfg.RevisitEdgePenalty = 1.0;
            TRouteScorer scorer(g.Graph, cfg);
            TTimeBudget budget = TTimeBudget::FromSeconds(5.0);
            const TSearchResult result = finder.Find(req, g.Graph, scorer, budget);
            EXPECT_FALSE(AnyCandidateReaches(result, g.U))
                << "without the penalty the route retraces the top (no fresh ground)";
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
