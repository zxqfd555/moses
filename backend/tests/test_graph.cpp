#include <gtest/gtest.h>

#include "moses/graph/osm_parser.h"
#include "moses/algorithms/pathfinder.h"

#include "test_helpers.h"

using namespace NMoses;

namespace {
    // Coordinates from the fixture (see tests/fixtures/overpass_sample.json).
    const TGeoPoint A{48.7000, 2.1000};
    const TGeoPoint B{48.7000, 2.1010};
    const TGeoPoint C{48.7000, 2.1020};
    const TGeoPoint D{48.7010, 2.1020};

    TOsmParser ParsedFixture() {
        TOsmParser parser;
        parser.AddOverpassJson(NMosesTest::LoadFixtureJson("overpass_sample.json"));
        return parser;
    }

    TEST(OsmParser, ClassifyHighwayKinds) {
        EXPECT_EQ(ClassifyHighway("primary"), EWayKind::MajorHighway);
        EXPECT_EQ(ClassifyHighway("residential"), EWayKind::MinorRoad);
        EXPECT_EQ(ClassifyHighway("path"), EWayKind::Path);
        EXPECT_EQ(ClassifyHighway("footway"), EWayKind::Path);
        EXPECT_EQ(ClassifyHighway("nonsense"), EWayKind::Unknown);
    }

    TEST(OsmParser, ClassifyPoiKinds) {
        EXPECT_EQ(ClassifyPoiNode({{"historic", "castle"}})->Kind, EPoiKind::Castle);
        EXPECT_EQ(ClassifyPoiNode({{"tourism", "viewpoint"}})->Kind, EPoiKind::Belvedere);
        EXPECT_EQ(ClassifyPoiNode({{"tourism", "attraction"}})->Kind, EPoiKind::TouristAttraction);
        EXPECT_EQ(ClassifyPoiNode({{"amenity", "drinking_water"}})->Kind, EPoiKind::DrinkingWater);
        EXPECT_EQ(ClassifyPoiNode({{"natural", "beach"}})->Kind, EPoiKind::Beach);
        EXPECT_EQ(ClassifyPoiNode({{"tourism", "museum"}})->Kind, EPoiKind::Other);
        EXPECT_FALSE(ClassifyPoiNode({{"shop", "bakery"}}).has_value());
    }

    TEST(OsmParser, ClassifyPoiSubtypes) {
        // The subtype is what makes a generic "other" point understandable.
        auto monument = ClassifyPoiNode({{"historic", "monument"}});
        ASSERT_TRUE(monument.has_value());
        EXPECT_EQ(monument->Kind, EPoiKind::Other);
        EXPECT_EQ(monument->Subtype, "monument");

        EXPECT_EQ(ClassifyPoiNode({{"tourism", "artwork"}})->Subtype, "artwork");
        EXPECT_EQ(ClassifyPoiNode({{"natural", "spring"}})->Subtype, "spring");
        EXPECT_EQ(ClassifyPoiNode({{"leisure", "garden"}})->Subtype, "garden");
    }

    TEST(OsmParser, DerivePoiLink) {
        EXPECT_EQ(DerivePoiLink({{"website", "https://example.org"}}), "https://example.org");
        EXPECT_EQ(DerivePoiLink({{"wikipedia", "fr:Château de la Madeleine"}}),
                  "https://fr.wikipedia.org/wiki/Château_de_la_Madeleine");
        EXPECT_EQ(DerivePoiLink({{"wikidata", "Q123"}}), "https://www.wikidata.org/wiki/Q123");
        EXPECT_EQ(DerivePoiLink({{"shop", "bakery"}}), "");
    }

    TEST(OsmParser, CountsElements) {
        const TOsmParser parser = ParsedFixture();
        EXPECT_EQ(parser.HighwayCount(), 3u);
        EXPECT_GE(parser.WaterVertexCount(), 2u);  // densified, so at least the raw vertices
        EXPECT_EQ(parser.ParkRingCount(), 1u);
        EXPECT_EQ(parser.PoiCount(), 3u);            // castle, viewpoint, drinking water
        EXPECT_EQ(parser.AmenityCount(), 3u);        // water, toilets, picnic table
    }

    TEST(OsmParser, ClassifyChurch) {
        EXPECT_EQ(ClassifyPoiNode({{"amenity", "place_of_worship"}})->Kind, EPoiKind::Church);
        EXPECT_EQ(ClassifyPoiNode({{"amenity", "place_of_worship"}})->Subtype, "church");
        EXPECT_EQ(ClassifyPoiNode({{"building", "chapel"}})->Kind, EPoiKind::Church);
    }

    TEST(OsmParser, ExtractsPoiFromWay) {
        // A museum mapped as an area (way) should become a POI at its centroid.
        const auto json = nlohmann::json::parse(R"({"elements":[
            {"type":"way","id":1,"tags":{"tourism":"museum","name":"Area Museum"},
             "geometry":[{"lat":48.70,"lon":2.10},{"lat":48.70,"lon":2.101},
                         {"lat":48.701,"lon":2.101},{"lat":48.701,"lon":2.10}]}
        ]})");
        TOsmParser parser;
        parser.AddOverpassJson(json);
        const TGraph g = parser.Build();
        ASSERT_EQ(g.Pois().size(), 1u);
        EXPECT_EQ(g.Pois()[0].Kind, EPoiKind::Other);
        EXPECT_EQ(g.Pois()[0].Subtype, "museum");
        EXPECT_NEAR(g.Pois()[0].Location.Lat, 48.7005, 1e-4);  // centroid
    }

    namespace {
        int CountCastles(const TGraph& g) {
            int castles = 0;
            for (const auto& p : g.Pois()) {
                if (p.Kind == EPoiKind::Castle) ++castles;
            }
            return castles;
        }
    } // namespace

    TEST(Graph, CastleKeptWhenVisitorAccessDocumented) {
        // Opening hours / visitor hours / a fee keep a castle/manor even with nothing
        // mapped around it.
        for (const std::string tags : {
                 R"({"historic":"castle","opening_hours":"Mo-Su 09:00-17:00"})",
                 R"({"historic":"fort","opening_hours:visitors":"Apr-Oct 10:00-18:00"})",
                 R"({"historic":"manor","fee":"yes"})"}) {
            TOsmParser parser;
            parser.AddOverpassJson(nlohmann::json::parse(
                R"({"elements":[{"type":"node","id":1,"lat":48.70,"lon":2.10,"tags":)" + tags + "}]}"));
            EXPECT_EQ(CountCastles(parser.Build()), 1) << tags;
        }
    }

    TEST(Graph, CastleKeptByCategoryDiversity) {
        // No visitor access, but >=5 DISTINCT categories within 350 m -> kept.
        // Categories here: castle, viewpoint, church, memorial, museum = 5.
        const auto rich = nlohmann::json::parse(R"({"elements":[
            {"type":"node","id":1,"lat":48.70,"lon":2.10,"tags":{"historic":"castle"}},
            {"type":"node","id":2,"lat":48.7003,"lon":2.10,"tags":{"tourism":"viewpoint"}},
            {"type":"node","id":3,"lat":48.70,"lon":2.1004,"tags":{"amenity":"place_of_worship"}},
            {"type":"node","id":4,"lat":48.7002,"lon":2.1002,"tags":{"historic":"memorial"}},
            {"type":"node","id":5,"lat":48.7001,"lon":2.1003,"tags":{"tourism":"museum"}}
        ]})");
        TOsmParser parser;
        parser.AddOverpassJson(rich);
        const TGraph g = parser.Build();
        EXPECT_EQ(CountCastles(g), 1) << ">=5 categories keeps the castle";
        for (const auto& p : g.Pois()) {
            if (p.Kind == EPoiKind::Castle) {
                EXPECT_EQ(p.NearbyCategories, 5) << "diversity is stamped for scoring";
            }
        }
    }

    TEST(Graph, CastleDroppedWhenIsolated) {
        // No visitor access, only 3 categories, no toilets, few points -> dropped.
        const auto sparse = nlohmann::json::parse(R"({"elements":[
            {"type":"node","id":1,"lat":48.70,"lon":2.10,"tags":{"historic":"castle"}},
            {"type":"node","id":2,"lat":48.7003,"lon":2.10,"tags":{"tourism":"viewpoint"}},
            {"type":"node","id":3,"lat":48.7002,"lon":2.1002,"tags":{"historic":"memorial"}}
        ]})");
        TOsmParser parser;
        parser.AddOverpassJson(sparse);
        EXPECT_EQ(CountCastles(parser.Build()), 0)
            << "3 categories, no toilets, <15 points -> dropped";
    }

    TEST(Graph, CastleKeptByToiletsOrPointDensity) {
        // 3 categories AND toilets present -> kept (castle, viewpoint, toilets).
        const auto withWc = nlohmann::json::parse(R"({"elements":[
            {"type":"node","id":1,"lat":48.70,"lon":2.10,"tags":{"historic":"castle"}},
            {"type":"node","id":2,"lat":48.7003,"lon":2.10,"tags":{"tourism":"viewpoint"}},
            {"type":"node","id":3,"lat":48.7002,"lon":2.1002,"tags":{"amenity":"toilets"}}
        ]})");
        {
            TOsmParser parser;
            parser.AddOverpassJson(withWc);
            EXPECT_EQ(CountCastles(parser.Build()), 1) << "3 categories + toilets keeps the castle";
        }

        // >=15 points within 350 m keep it even with only 2 categories (castle + water).
        nlohmann::json elements = nlohmann::json::array();
        elements.push_back({{"type", "node"}, {"id", 1}, {"lat", 48.70}, {"lon", 2.10},
                            {"tags", {{"historic", "castle"}}}});
        for (int i = 0; i < 15; ++i) {
            elements.push_back({{"type", "node"}, {"id", 100 + i}, {"lat", 48.70 + 0.0001 * i},
                                {"lon", 2.1001}, {"tags", {{"amenity", "drinking_water"}}}});
        }
        {
            TOsmParser parser;
            parser.AddOverpassJson(nlohmann::json{{"elements", elements}});
            EXPECT_EQ(CountCastles(parser.Build()), 1) << ">=15 points keeps the castle";
        }
    }

    TEST(OsmParser, WikipediaOnlyFromWikipediaTag) {
        // wikidata alone must NOT count as "on Wikipedia"; only a real wikipedia tag.
        const auto json = nlohmann::json::parse(R"({"elements":[
            {"type":"node","id":1,"lat":48.700,"lon":2.100,"tags":{"historic":"monument","wikidata":"Q42"}},
            {"type":"node","id":2,"lat":48.701,"lon":2.101,"tags":{"historic":"monument","wikipedia":"fr:Truc"}}
        ]})");
        TOsmParser parser;
        parser.AddOverpassJson(json);
        const TGraph g = parser.Build();
        ASSERT_EQ(g.Pois().size(), 2u);
        // Pois keep input order.
        EXPECT_FALSE(g.Pois()[0].OnWikipedia) << "wikidata-only is not Wikipedia";
        EXPECT_TRUE(g.Pois()[0].WikipediaUrl.empty());
        EXPECT_TRUE(g.Pois()[1].OnWikipedia);
        EXPECT_NE(g.Pois()[1].WikipediaUrl.find("wikipedia.org"), std::string::npos);
    }

    TEST(OsmParser, ClassifyAmenities) {
        EXPECT_EQ(ClassifyAmenityNode({{"amenity", "drinking_water"}}), "water");
        EXPECT_EQ(ClassifyAmenityNode({{"natural", "spring"}}), "water");
        EXPECT_EQ(ClassifyAmenityNode({{"amenity", "toilets"}}), "toilets");
        EXPECT_EQ(ClassifyAmenityNode({{"leisure", "picnic_table"}}), "picnic_table");
        EXPECT_FALSE(ClassifyAmenityNode({{"historic", "castle"}}).has_value());
    }

    TEST(Graph, NodesAndEdges) {
        const TGraph g = ParsedFixture().Build();
        // Unique vertices A,B,C,D shared across ways.
        EXPECT_EQ(g.NodeCount(), 4u);
        // path A-B, B-C (2) + residential C-D (1) + primary A-D (1) = 4 undirected
        // => 8 directed edges.
        EXPECT_EQ(g.EdgeCount(), 8u);
        EXPECT_EQ(g.Pois().size(), 3u);
        EXPECT_EQ(g.Amenities().size(), 3u);
    }

    TEST(Graph, NearestNode) {
        const TGraph g = ParsedFixture().Build();
        auto na = g.NearestNode(A);
        ASSERT_TRUE(na.has_value());
        EXPECT_NEAR(g.NodeLocation(*na).Lon, A.Lon, 1e-9);
        // A query a few meters off should still snap to the closest vertex.
        auto off = g.NearestNode(TGeoPoint{48.70001, 2.10001});
        ASSERT_TRUE(off.has_value());
        EXPECT_EQ(*off, *na);
    }

    TEST(Graph, EdgeClassification) {
        const TGraph g = ParsedFixture().Build();
        const uint32_t a = *g.NearestNode(A);
        const uint32_t b = *g.NearestNode(B);
        const uint32_t c = *g.NearestNode(C);
        const uint32_t d = *g.NearestNode(D);

        ASSERT_TRUE(g.EdgeBetween(a, b).has_value());
        EXPECT_EQ(g.EdgeBetween(a, b)->Kind, EWayKind::Path);
        EXPECT_EQ(g.EdgeBetween(c, d)->Kind, EWayKind::MinorRoad);
        EXPECT_EQ(g.EdgeBetween(a, d)->Kind, EWayKind::MajorHighway);
    }

    TEST(Graph, AlongWaterAttribute) {
        const TGraph g = ParsedFixture().Build();
        const uint32_t a = *g.NearestNode(A);
        const uint32_t b = *g.NearestNode(B);
        const uint32_t c = *g.NearestNode(C);
        // B-C runs beside the river; A-B does not.
        EXPECT_TRUE(g.EdgeBetween(b, c)->Attrs.AlongWater);
        EXPECT_FALSE(g.EdgeBetween(a, b)->Attrs.AlongWater);
    }

    TEST(Graph, InParkAttribute) {
        const TGraph g = ParsedFixture().Build();
        const uint32_t c = *g.NearestNode(C);
        const uint32_t d = *g.NearestNode(D);
        // C-D's midpoint lies inside the park polygon.
        EXPECT_TRUE(g.EdgeBetween(c, d)->Attrs.InPark);
    }

    TEST(Pathfinder, ShortestDistancesAndPath) {
        const TGraph g = ParsedFixture().Build();
        const uint32_t a = *g.NearestNode(A);
        const uint32_t c = *g.NearestNode(C);

        const std::vector<double> dist = ShortestDistancesFrom(g, a);
        const double expected = HaversineMeters(A, B) + HaversineMeters(B, C);
        EXPECT_NEAR(dist[c], expected, 1.0) << "A->C should go via the path A-B-C";

        const TPathResult path = ShortestPath(g, a, c);
        ASSERT_TRUE(path.Found);
        EXPECT_EQ(path.Nodes.front(), a);
        EXPECT_EQ(path.Nodes.back(), c);
        EXPECT_NEAR(path.LengthMeters, expected, 1.0);
    }

    TEST(Pathfinder, UnreachableReturnsInfinity) {
        // An isolated two-node graph: node 1 is unreachable from node 0.
        TGraphBuilder builder;
        const uint32_t n0 = builder.AddNode(TGeoPoint{48.0, 2.0});
        const uint32_t n1 = builder.AddNode(TGeoPoint{49.0, 3.0});
        (void)n0;
        (void)n1;
        const TGraph g = builder.Build();
        const std::vector<double> dist = ShortestDistancesFrom(g, 0);
        EXPECT_EQ(dist[1], INF_DISTANCE);
        EXPECT_FALSE(ShortestPath(g, 0, 1).Found);
    }
} // namespace
