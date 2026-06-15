#include <gtest/gtest.h>

#include <filesystem>

#include "moses/graph/pbf_tile_source.h"

#include "test_helpers.h"

using namespace NMoses;

namespace {
    constexpr double TILE = 0.05;

    TEST(PbfTileSource, FetchMissingTileIsEmpty) {
        const std::string cache = NMosesTest::TempPath("pbf_empty");
        std::filesystem::remove_all(cache);
        NMosesTest::StageRegionIndex(cache);
        NMosesTest::TFakeHttpClient http;
        TPbfTileSource source(http, cache, TILE);
        const nlohmann::json t = source.FetchTile(TileOf(TGeoPoint{48.70, 2.10}, TILE));
        EXPECT_TRUE(t.at("elements").empty());
        std::filesystem::remove_all(cache);
    }

    TEST(PbfTileSource, DownloadsExtractOnceThenCachesTiles) {
        const std::string cache = NMosesTest::TempPath("pbf_dl");
        std::filesystem::remove_all(cache);
        NMosesTest::StageRegionIndex(cache);

        NMosesTest::TFakeHttpClient http;
        // The fake "extract" is not a real PBF; TileFromPbf will fail to parse it and
        // fall back to writing empty tiles. That still exercises the whole plumbing:
        // download-once, group-by-region, cache-per-tile.
        http.NextStatus = 200;
        http.NextBody = "not-a-real-pbf";

        TPbfTileSource source(http, cache, TILE);
        const TTile parisTile = TileOf(TGeoPoint{48.70, 2.10}, TILE);

        source.PrepareTiles({parisTile}, nullptr);
        EXPECT_EQ(http.DownloadCalls, 1) << "the region extract is downloaded once";
        EXPECT_TRUE(source.IsCached(parisTile));
        EXPECT_TRUE(source.FetchTile(parisTile).at("elements").is_array());

        // Second prepare: extract already on disk, tile already cached -> no download.
        source.PrepareTiles({parisTile}, nullptr);
        EXPECT_EQ(http.DownloadCalls, 1) << "cached extract + tile must not re-download";

        std::filesystem::remove_all(cache);
    }

    TEST(PbfTileSource, OrphanTileNoDownload) {
        const std::string cache = NMosesTest::TempPath("pbf_orphan");
        std::filesystem::remove_all(cache);
        NMosesTest::StageRegionIndex(cache);

        NMosesTest::TFakeHttpClient http;
        TPbfTileSource source(http, cache, TILE);
        // A tile outside every known region: no extract to download. We deliberately
        // do NOT cache it, so that adding a region covering it later is not shadowed
        // by a stale empty tile. FetchTile still yields an empty tile for it.
        const TTile farTile = TileOf(TGeoPoint{0.0, -40.0}, TILE);
        source.PrepareTiles({farTile}, nullptr);
        EXPECT_EQ(http.DownloadCalls, 0);
        EXPECT_FALSE(source.IsCached(farTile));
        EXPECT_TRUE(source.FetchTile(farTile).at("elements").empty());

        std::filesystem::remove_all(cache);
    }
} // namespace
