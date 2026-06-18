#include <gtest/gtest.h>

#include "moses/algorithms/scorer.h"
#include "moses/algorithms/scoring_config.h"
#include "moses/graph/graph.h"

#include "test_helpers.h"

using namespace NMoses;

namespace {
    TEST(ScoringConfig, DefaultsMatchSpec) {
        TScoringConfig cfg;
        EXPECT_DOUBLE_EQ(cfg.PerMeterScore(EWayKind::MajorHighway, {}), 1.0);
        EXPECT_DOUBLE_EQ(cfg.PerMeterScore(EWayKind::MinorRoad, {}), 3.0);
        EXPECT_DOUBLE_EQ(cfg.PerMeterScore(EWayKind::Path, {}), 5.0);
        EXPECT_DOUBLE_EQ(cfg.PerMeterScore(EWayKind::Unknown, {}), 3.0) << "unknown ~ minor road";
        EXPECT_DOUBLE_EQ(cfg.PoiBonus(EPoiKind::Castle), 1000.0);
    }

    TEST(ScoringConfig, SubtypePhotoAndHeritageBonuses) {
        TScoringConfig cfg;

        // Subtype overrides replace the generic kind bonus (artwork/memorial are
        // both kind Other, normally 500).
        TPoi artwork{.Kind = EPoiKind::Other, .Subtype = "artwork"};
        TPoi memorial{.Kind = EPoiKind::Other, .Subtype = "memorial"};
        TPoi plain{.Kind = EPoiKind::Other, .Subtype = "monument"};
        EXPECT_DOUBLE_EQ(cfg.PoiBonus(artwork), 200.0);
        EXPECT_DOUBLE_EQ(cfg.PoiBonus(memorial), 200.0);
        EXPECT_DOUBLE_EQ(cfg.PoiBonus(plain), cfg.OtherBonus) << "no override -> kind bonus";

        // A photo adds 50, heritage adds 150, and they stack on top of the base.
        TPoi withPhoto{.Kind = EPoiKind::Other, .Subtype = "artwork", .PhotoUrl = "http://x/y.jpg"};
        EXPECT_DOUBLE_EQ(cfg.PoiBonus(withPhoto), 200.0 + 50.0);

        TPoi heritageChurch{.Kind = EPoiKind::Church, .Subtype = "church", .IsHeritage = true};
        EXPECT_DOUBLE_EQ(cfg.PoiBonus(heritageChurch), cfg.ChurchBonus + 150.0);

        TPoi loaded{.Kind = EPoiKind::Other, .Subtype = "memorial",
                    .PhotoUrl = "http://x/y.jpg", .IsHeritage = true};
        EXPECT_DOUBLE_EQ(cfg.PoiBonus(loaded), 200.0 + 50.0 + 150.0);
    }

    TEST(ScoringConfig, CastleDiversityAndChurchWikiBonuses) {
        TScoringConfig cfg;
        EXPECT_DOUBLE_EQ(cfg.ChurchBonus, 650.0);
        EXPECT_DOUBLE_EQ(cfg.WikipediaBonus, 150.0);

        // A castle's base scales with its surroundings: 1000 + 50/category + 10/point.
        TPoi castle{.Kind = EPoiKind::Castle, .Subtype = "castle"};
        castle.NearbyCategories = 8;
        castle.NearbyPoints = 18;
        EXPECT_DOUBLE_EQ(cfg.PoiBonus(castle), 1000.0 + 50.0 * 8 + 10.0 * 18);  // 1580
        castle.IsHeritage = true;
        EXPECT_DOUBLE_EQ(cfg.PoiBonus(castle), 1580.0 + 150.0);  // + heritage = 1730

        // An isolated castle (no surroundings) is just the flat base.
        TPoi lonely{.Kind = EPoiKind::Castle, .Subtype = "castle"};
        EXPECT_DOUBLE_EQ(cfg.PoiBonus(lonely), cfg.CastleBonus);

        // Church base 650, + 150 on Wikipedia (no special flat anymore).
        TPoi wikiChurch{.Kind = EPoiKind::Church, .Subtype = "church", .OnWikipedia = true};
        EXPECT_DOUBLE_EQ(cfg.PoiBonus(wikiChurch), 650.0 + 150.0);
    }

    TEST(ScoringConfig, AttributesStack) {
        TScoringConfig cfg;
        TWayAttributes parkWater;
        parkWater.AlongWater = true;
        parkWater.InPark = true;
        // Path (5) + along water (1) + park (2) = 8.
        EXPECT_DOUBLE_EQ(cfg.PerMeterScore(EWayKind::Path, parkWater), 8.0);
        EXPECT_DOUBLE_EQ(cfg.MaxPerMeterScore(), 8.0);

        // A forest path is worth exactly as much as a park path (each +2), and the
        // two don't stack (a forest is not also counted as a park).
        TWayAttributes forest;
        forest.InForest = true;
        TWayAttributes park;
        park.InPark = true;
        EXPECT_DOUBLE_EQ(cfg.PerMeterScore(EWayKind::Path, forest), 7.0);
        EXPECT_DOUBLE_EQ(cfg.PerMeterScore(EWayKind::Path, forest),
                         cfg.PerMeterScore(EWayKind::Path, park));
    }

    TEST(ScoringConfig, JsoncOverrideLoads) {
        const TScoringConfig cfg =
            TScoringConfig::LoadFromFile(NMosesTest::FixturePath("scoring_override.json"));
        EXPECT_DOUBLE_EQ(cfg.PathPerMeter, 10.0) << "overridden";
        EXPECT_DOUBLE_EQ(cfg.MinorRoadPerMeter, 3.0) << "kept default";
        EXPECT_DOUBLE_EQ(cfg.CastleBonus, 5000.0);
        EXPECT_DOUBLE_EQ(cfg.PoiVisitRadiusMeters, 30.0);
    }

    TEST(ScoringConfig, MissingFileFallsBackToDefaults) {
        const TScoringConfig cfg = TScoringConfig::LoadFromFile("/no/such/file.json");
        EXPECT_DOUBLE_EQ(cfg.PathPerMeter, 5.0);
    }

    // Build a short straight path A-B-C of car-free path edges.
    struct TLineGraph {
        TGraph Graph;
        uint32_t A, B, C;
        double LenAB, LenBC;
    };

    TLineGraph MakeLineGraph() {
        const TGeoPoint a{48.700, 2.100}, b{48.700, 2.101}, c{48.700, 2.102};
        TGraphBuilder builder;
        const uint32_t na = builder.AddNode(a);
        const uint32_t nb = builder.AddNode(b);
        const uint32_t nc = builder.AddNode(c);
        builder.AddEdge(na, nb, EWayKind::Path, {});
        builder.AddEdge(nb, nc, EWayKind::Path, {});
        TLineGraph g{builder.Build(), na, nb, nc, HaversineMeters(a, b), HaversineMeters(b, c)};
        return g;
    }

    TEST(Scorer, PerMeterScore) {
        const TLineGraph g = MakeLineGraph();
        TScoringConfig cfg;
        TRouteScorer scorer(g.Graph, cfg);
        const TScoredRoute scored = scorer.Score({g.A, g.B, g.C});
        EXPECT_NEAR(scored.PerMeterScore, 5.0 * (g.LenAB + g.LenBC), 1e-6);
        EXPECT_NEAR(scored.LengthMeters, g.LenAB + g.LenBC, 1e-6);
        EXPECT_DOUBLE_EQ(scored.PoiScore, 0.0);
    }

    TEST(Scorer, RewalkZeroesRepeatedGround) {
        const TLineGraph g = MakeLineGraph();
        TScoringConfig cfg;
        TRouteScorer scorer(g.Graph, cfg);
        // Out and back over A-B: the return leg is re-walked ground -> scores 0.
        const TScoredRoute scored = scorer.Score({g.A, g.B, g.A});
        EXPECT_NEAR(scored.PerMeterScore, 5.0 * g.LenAB, 1e-6);
        EXPECT_NEAR(scored.LengthMeters, 2.0 * g.LenAB, 1e-6);
    }

    TEST(Scorer, PoiBonusCounted) {
        const TLineGraph g = MakeLineGraph();
        TGraphBuilder builder;
        const uint32_t na = builder.AddNode({48.700, 2.100});
        const uint32_t nb = builder.AddNode({48.700, 2.101});
        const uint32_t nc = builder.AddNode({48.700, 2.102});
        builder.AddEdge(na, nb, EWayKind::Path, {});
        builder.AddEdge(nb, nc, EWayKind::Path, {});
        // A castle right on B.
        builder.AddPoi(TPoi{.Location = {48.700, 2.101}, .Kind = EPoiKind::Castle, .Name = "Castle"});
        TGraph graph = builder.Build();

        TScoringConfig cfg;
        TRouteScorer scorer(graph, cfg);
        const TScoredRoute scored = scorer.Score({na, nb, nc});
        EXPECT_DOUBLE_EQ(scored.PoiScore, 1000.0);
        ASSERT_EQ(scored.VisitedPois.size(), 1u);
        EXPECT_EQ(scored.VisitedPois[0].Kind, EPoiKind::Castle);
    }

    TEST(Scorer, WikipediaBonus) {
        const TLineGraph g = MakeLineGraph();
        TGraphBuilder builder;
        const uint32_t na = builder.AddNode({48.700, 2.100});
        const uint32_t nb = builder.AddNode({48.700, 2.101});
        const uint32_t nc = builder.AddNode({48.700, 2.102});
        builder.AddEdge(na, nb, EWayKind::Path, {});
        builder.AddEdge(nb, nc, EWayKind::Path, {});
        // A castle that is documented on Wikipedia.
        builder.AddPoi(TPoi{.Location = {48.700, 2.101},
                            .Kind = EPoiKind::Castle,
                            .Name = "Famous Castle",
                            .OnWikipedia = true});
        TGraph graph = builder.Build();

        TScoringConfig cfg;
        TRouteScorer scorer(graph, cfg);
        // Castle base (1000; no surroundings stamped here) + Wikipedia (150) = 1150.
        EXPECT_DOUBLE_EQ(scorer.Score({na, nb, nc}).PoiScore, 1150.0);
    }

    TEST(Scorer, ChurchBonusAndWikipedia) {
        TScoringConfig cfg;
        auto scoreChurch = [&](bool onWiki) {
            TGraphBuilder builder;
            const uint32_t na = builder.AddNode({48.700, 2.100});
            const uint32_t nb = builder.AddNode({48.700, 2.101});
            builder.AddEdge(na, nb, EWayKind::Path, {});
            builder.AddPoi(TPoi{.Location = {48.700, 2.1005},
                                .Kind = EPoiKind::Church,
                                .Name = "St. Test",
                                .OnWikipedia = onWiki});
            TGraph graph = builder.Build();
            TRouteScorer scorer(graph, cfg);
            return scorer.Score({na, nb}).PoiScore;
        };
        EXPECT_DOUBLE_EQ(scoreChurch(false), 650.0) << "plain church";
        EXPECT_DOUBLE_EQ(scoreChurch(true), 800.0) << "church (650) + Wikipedia (150)";
    }

    TEST(Scorer, WikipediaBonusOnlyForEligibleKinds) {
        // A fountain tagged on Wikipedia is still just a fountain: no Wikipedia
        // bonus, because DrinkingWater is not in WikipediaEligibleKinds.
        TGraphBuilder builder;
        const uint32_t na = builder.AddNode({48.700, 2.100});
        const uint32_t nb = builder.AddNode({48.700, 2.101});
        builder.AddEdge(na, nb, EWayKind::Path, {});
        builder.AddPoi(TPoi{.Location = {48.700, 2.1005},
                            .Kind = EPoiKind::DrinkingWater,
                            .Name = "Wiki Fountain",
                            .OnWikipedia = true});
        TGraph graph = builder.Build();

        TScoringConfig cfg;
        TRouteScorer scorer(graph, cfg);
        // Drinking water (150) with NO Wikipedia bonus added.
        EXPECT_DOUBLE_EQ(scorer.Score({na, nb}).PoiScore, 150.0);

        // If we make it eligible, the Wikipedia bonus applies again.
        cfg.WikipediaEligibleKinds.insert(EPoiKind::DrinkingWater);
        TRouteScorer eligibleScorer(graph, cfg);
        EXPECT_DOUBLE_EQ(eligibleScorer.Score({na, nb}).PoiScore, 300.0);  // 150 + 150
    }

    TEST(Scorer, DrinkingWaterSpacingCap) {
        // Two fountains ~150 m apart on a path: spacing cap (3 km) counts only one.
        TGraphBuilder builder;
        const uint32_t na = builder.AddNode({48.700, 2.1000});
        const uint32_t nb = builder.AddNode({48.700, 2.1040});  // ~290 m east
        builder.AddEdge(na, nb, EWayKind::Path, {});
        builder.AddPoi(TPoi{.Location = {48.700, 2.1010}, .Kind = EPoiKind::DrinkingWater, .Name = "F1"});
        builder.AddPoi(TPoi{.Location = {48.700, 2.1030}, .Kind = EPoiKind::DrinkingWater, .Name = "F2"});
        TGraph graph = builder.Build();

        TScoringConfig cfg;
        TRouteScorer scorer(graph, cfg);
        const TScoredRoute scored = scorer.Score({na, nb});
        EXPECT_DOUBLE_EQ(scored.PoiScore, 150.0) << "only the first fountain counts within 3 km";
    }

    TEST(Scorer, FindPoisAlongPolylineByRadius) {
        // A path along lat 48.700; one amenity sits right on it, one is far north.
        const std::vector<TGeoPoint> polyline{{48.700, 2.100}, {48.700, 2.101}, {48.700, 2.102}};
        std::vector<TPoi> candidates{
            TPoi{.Location = {48.7000, 2.1010}, .Kind = EPoiKind::Other, .Subtype = "water"},  // on path
            TPoi{.Location = {48.7050, 2.1010}, .Kind = EPoiKind::Other, .Subtype = "toilets"}, // ~550 m away
        };
        const std::vector<TPoi> near = FindPoisAlongPolyline(polyline, candidates, 60.0);
        ASSERT_EQ(near.size(), 1u);
        EXPECT_EQ(near[0].Subtype, "water");
    }

    TEST(Scorer, ExtraPlaceNegativeBonus) {
        const TLineGraph g = MakeLineGraph();
        TScoringConfig cfg;
        std::vector<TPoi> extra{
            TPoi{.Location = {48.700, 2.101}, .Kind = EPoiKind::Other, .Name = "Dump", .OverrideBonus = -200.0}};
        TRouteScorer scorer(g.Graph, cfg, extra);
        const TScoredRoute scored = scorer.Score({g.A, g.B, g.C});
        // Per-meter stays positive; the negative extra place drags the total down.
        EXPECT_DOUBLE_EQ(scored.PoiScore, -200.0);
        EXPECT_LT(scored.Score, scored.PerMeterScore);
    }
} // namespace
