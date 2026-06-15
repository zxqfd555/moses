#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>

#include "moses/graph/elevation.h"

#include "test_helpers.h"

using namespace NMoses;

namespace {
    const char* THREE_POINT_RESPONSE = R"({"results":[
        {"latitude":48.700,"longitude":2.100,"elevation":100.0},
        {"latitude":48.701,"longitude":2.101,"elevation":110.0},
        {"latitude":48.702,"longitude":2.102,"elevation":105.0}
    ]})";

    TEST(Elevation, LookupAndCache) {
        const std::string cache = NMosesTest::TempPath("ele_cache.json");
        std::filesystem::remove(cache);

        NMosesTest::TFakeHttpClient http;
        http.NextBody = THREE_POINT_RESPONSE;

        TElevation elevation(http, cache);
        const std::vector<TGeoPoint> pts{{48.700, 2.100}, {48.701, 2.101}, {48.702, 2.102}};

        const std::vector<double> first = elevation.Lookup(pts);
        ASSERT_EQ(first.size(), 3u);
        EXPECT_DOUBLE_EQ(first[0], 100.0);
        EXPECT_DOUBLE_EQ(first[1], 110.0);
        EXPECT_EQ(http.PostCalls, 1);

        // Second lookup of the same points must be served from the in-memory cache.
        const std::vector<double> second = elevation.Lookup(pts);
        EXPECT_EQ(http.PostCalls, 1) << "cached coordinates must not re-query";
        EXPECT_DOUBLE_EQ(second[2], 105.0);

        std::filesystem::remove(cache);
    }

    TEST(Elevation, FillRouteGainAndLoss) {
        const std::string cache = NMosesTest::TempPath("ele_route.json");
        std::filesystem::remove(cache);

        NMosesTest::TFakeHttpClient http;
        http.NextBody = THREE_POINT_RESPONSE;

        TElevation elevation(http, cache);
        TRoute route;
        route.Polyline = {{48.700, 2.100}, {48.701, 2.101}, {48.702, 2.102}};

        elevation.FillRouteElevation(route);
        // Profile 100 -> 110 -> 105: ascent 10, descent 5.
        EXPECT_DOUBLE_EQ(route.ElevationGainMeters, 10.0);
        EXPECT_DOUBLE_EQ(route.ElevationLossMeters, 5.0);

        std::filesystem::remove(cache);
    }

    TEST(Elevation, NetworkFailureLeavesZeroProfile) {
        const std::string cache = NMosesTest::TempPath("ele_fail.json");
        std::filesystem::remove(cache);

        NMosesTest::TFakeHttpClient http;
        http.NextStatus = 500;

        TElevation elevation(http, cache);
        TRoute route;
        route.Polyline = {{48.700, 2.100}, {48.701, 2.101}};
        elevation.FillRouteElevation(route);
        EXPECT_DOUBLE_EQ(route.ElevationGainMeters, 0.0);
        EXPECT_DOUBLE_EQ(route.ElevationLossMeters, 0.0);

        std::filesystem::remove(cache);
    }
} // namespace
