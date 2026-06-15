#include <gtest/gtest.h>

#include "moses/formats/json.h"

using namespace NMoses;

namespace {
    TEST(FormatsJson, GeoPointRoundTrip) {
        const TGeoPoint p{48.8606, 2.3376};
        const nlohmann::json j = p;
        // Compact [lat, lon] array form.
        ASSERT_TRUE(j.is_array());
        EXPECT_DOUBLE_EQ(j.at(0).get<double>(), 48.8606);
        const auto back = j.get<TGeoPoint>();
        EXPECT_EQ(back, p);
    }

    TEST(FormatsJson, RouteRequestLoopDefaults) {
        const auto j = nlohmann::json::parse(R"({"start":[48.7,2.0]})");
        const auto req = j.get<TRouteRequest>();
        EXPECT_TRUE(req.IsLoop()) << "no end -> loop";
        EXPECT_DOUBLE_EQ(req.MinLengthMeters, DEFAULT_MIN_LENGTH_M);
        EXPECT_DOUBLE_EQ(req.MaxLengthMeters, DEFAULT_MAX_LENGTH_M);
    }

    TEST(FormatsJson, RouteRequestPointToPoint) {
        const auto j = nlohmann::json::parse(
            R"({"start":[48.7,2.0],"end":[48.75,2.1],"minLengthMeters":1000,"maxLengthMeters":5000,"solver":"poi_combination","maxSolveSeconds":12})");
        const auto req = j.get<TRouteRequest>();
        ASSERT_FALSE(req.IsLoop());
        EXPECT_EQ(req.End->Lat, 48.75);
        EXPECT_DOUBLE_EQ(req.MaxLengthMeters, 5000.0);
        EXPECT_EQ(req.Solver, "poi_combination");
        EXPECT_DOUBLE_EQ(req.MaxSolveSeconds, 12.0);
    }

    TEST(FormatsJson, RouteSerialisation) {
        TRoute route;
        route.Polyline = {TGeoPoint{48.7, 2.0}, TGeoPoint{48.71, 2.01}};
        route.LengthMeters = 1234.5;
        route.Score = 999.0;
        route.VisitedPois.push_back(
            TPoi{.Location = TGeoPoint{48.705, 2.005}, .Kind = EPoiKind::Castle, .Name = "Test Castle"});

        const nlohmann::json j = route;
        EXPECT_EQ(j.at("polyline").size(), 2u);
        EXPECT_DOUBLE_EQ(j.at("lengthMeters").get<double>(), 1234.5);
        EXPECT_EQ(j.at("pois").at(0).at("kind").get<std::string>(), "castle");
    }
} // namespace
