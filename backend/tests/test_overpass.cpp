#include <gtest/gtest.h>

#include <filesystem>

#include "moses/graph/overpass.h"

#include "test_helpers.h"

using namespace NMoses;

namespace {
    TEST(Overpass, BuildQueryContainsBboxAndFilters) {
        NMosesTest::TFakeHttpClient http;
        TOverpassDownloader downloader(http, NMosesTest::TempPath("ovp_query"));
        const std::string q = downloader.BuildQuery(TTile{105, 2435});
        EXPECT_NE(q.find("[out:json]"), std::string::npos);
        EXPECT_NE(q.find("highway"), std::string::npos);
        EXPECT_NE(q.find("out geom"), std::string::npos);
    }

    TEST(Overpass, FetchesThenCaches) {
        const std::string cacheDir = NMosesTest::TempPath("ovp_cache");
        std::filesystem::remove_all(cacheDir);

        NMosesTest::TFakeHttpClient http;
        // The fake returns a minimal but valid Overpass document.
        http.NextBody = R"({"elements":[{"type":"node","id":1,"lat":48.7,"lon":2.1,"tags":{"tourism":"viewpoint"}}]})";

        // Fast retry policy so the test does not sleep.
        TOverpassDownloader downloader(http, cacheDir, "https://overpass-api.de/api/interpreter",
                                       DEFAULT_TILE_SIZE_DEG, {2, 0, 0});
        const TTile tile{105, 2435};
        EXPECT_FALSE(downloader.IsCached(tile));

        // First fetch hits the network and writes the cache.
        const nlohmann::json first = downloader.FetchTile(tile);
        EXPECT_EQ(http.PostCalls, 1);
        EXPECT_EQ(first.at("elements").size(), 1u);
        EXPECT_TRUE(downloader.IsCached(tile));

        // Second fetch is served from disk — no extra network call.
        const nlohmann::json second = downloader.FetchTile(tile);
        EXPECT_EQ(http.PostCalls, 1) << "cached tile must not re-download";
        EXPECT_EQ(second.at("elements").size(), 1u);

        std::filesystem::remove_all(cacheDir);
    }

    TEST(Overpass, NetworkFailureYieldsEmptyResult) {
        NMosesTest::TFakeHttpClient http;
        http.NextStatus = 0;
        http.NextError = "timeout";

        TOverpassDownloader downloader(http, NMosesTest::TempPath("ovp_fail"),
                                       "https://overpass-api.de/api/interpreter",
                                       DEFAULT_TILE_SIZE_DEG, {2, 0, 0});
        const nlohmann::json result = downloader.FetchTile(TTile{1, 1});
        // Graceful degradation: empty elements, nothing cached.
        EXPECT_TRUE(result.at("elements").empty());
        EXPECT_FALSE(downloader.IsCached(TTile{1, 1}));
    }
} // namespace
