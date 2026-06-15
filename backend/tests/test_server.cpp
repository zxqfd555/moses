#include <gtest/gtest.h>

#include <set>

#include "moses/formats/route.h"
#include "moses/server/geocode.h"
#include "moses/server/gpx.h"
#include "moses/server/http_server.h"

#include "test_helpers.h"

using namespace NMoses;

namespace {
    TEST(Gpx, ContainsTrackPoints) {
        TRoute route;
        route.Polyline = {{48.700, 2.100}, {48.701, 2.102}};
        const std::string gpx = RouteToGpx(route, "My Hike");
        EXPECT_NE(gpx.find("<?xml"), std::string::npos);
        EXPECT_NE(gpx.find("<gpx"), std::string::npos);
        EXPECT_NE(gpx.find("<name>My Hike</name>"), std::string::npos);
        EXPECT_NE(gpx.find("lat=\"48.7000000\""), std::string::npos);
        EXPECT_NE(gpx.find("lon=\"2.1020000\""), std::string::npos);
    }

    TEST(Gpx, EscapesName) {
        TRoute route;
        route.Polyline = {{48.7, 2.1}};
        const std::string gpx = RouteToGpx(route, "A & B <hike>");
        EXPECT_NE(gpx.find("A &amp; B &lt;hike&gt;"), std::string::npos);
    }

    TEST(UrlEncode, EncodesSpecialsKeepsUnreserved) {
        EXPECT_EQ(UrlEncode("Saint Remy"), "Saint%20Remy");
        EXPECT_EQ(UrlEncode("a-b_c.d~e"), "a-b_c.d~e");
    }

    TEST(Geocoder, ParsesPhotonAndCaches) {
        NMosesTest::TFakeHttpClient http;
        http.NextBody = R"({"type":"FeatureCollection","features":[
            {"geometry":{"type":"Point","coordinates":[2.0701,48.7065]},
             "properties":{"name":"Saint-Remy-les-Chevreuse","osm_key":"railway","osm_value":"station",
                           "state":"Ile-de-France","country":"France"}}
        ]})";

        TGeocoder geocoder(http);
        const nlohmann::json out = geocoder.Search("Saint Remy", "en");
        ASSERT_TRUE(out.is_array());
        ASSERT_EQ(out.size(), 1u);
        EXPECT_NE(out[0].at("label").get<std::string>().find("Saint-Remy"), std::string::npos);
        EXPECT_EQ(out[0].at("name"), "Saint-Remy-les-Chevreuse");
        // railway/station maps to a friendly category; context carries the region.
        EXPECT_EQ(out[0].at("category"), "Train station");
        EXPECT_NE(out[0].at("context").get<std::string>().find("Ile-de-France"), std::string::npos);
        EXPECT_DOUBLE_EQ(out[0].at("lat").get<double>(), 48.7065);
        EXPECT_DOUBLE_EQ(out[0].at("lon").get<double>(), 2.0701);
        EXPECT_EQ(http.GetCalls, 1);

        // Same query again is served from cache.
        geocoder.Search("Saint Remy", "en");
        EXPECT_EQ(http.GetCalls, 1) << "repeat query must hit the cache";
    }

    TEST(Geocoder, EmptyQueryReturnsEmpty) {
        NMosesTest::TFakeHttpClient http;
        TGeocoder geocoder(http);
        EXPECT_TRUE(geocoder.Search("", "en").empty());
        EXPECT_EQ(http.GetCalls, 0);
    }

    TEST(Token, IsHexAndUnique) {
        std::set<std::string> seen;
        for (int i = 0; i < 1000; ++i) {
            const std::string t = GenerateToken();
            EXPECT_EQ(t.size(), 32u);
            for (char c : t) {
                EXPECT_TRUE(std::isxdigit(static_cast<unsigned char>(c)));
            }
            EXPECT_TRUE(seen.insert(t).second) << "tokens must be unique";
        }
    }
} // namespace
