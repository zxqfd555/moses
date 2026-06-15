#include <gtest/gtest.h>

#include "moses/graph/regions.h"

#include "test_helpers.h"

using namespace NMoses;

namespace {
    // Build the resolver from the sample Geofabrik index (Île-de-France nested in
    // France). No network — the JSON is a fixture.
    TRegionIndex SampleIndex() {
        return TRegionIndex(NMosesTest::LoadFixtureJson("geofabrik_index_sample.json"));
    }

    TEST(Regions, LoadsExtractsFromIndex) {
        const TRegionIndex index = SampleIndex();
        EXPECT_TRUE(index.Loaded());
        EXPECT_EQ(index.Size(), 2u);
    }

    TEST(Regions, ResolvesToSmallestContainingExtract) {
        const TRegionIndex index = SampleIndex();
        // Central Paris lies inside both France and Île-de-France; we want the
        // smaller (more specific, less to download) one.
        const TRegion* region = index.RegionForPoint(TGeoPoint{48.70, 2.10});
        ASSERT_NE(region, nullptr);
        EXPECT_EQ(region->Name, "ile-de-france");
        EXPECT_NE(region->Url.find(".osm.pbf"), std::string::npos);
    }

    TEST(Regions, ResolvesToParentWhenOutsideSubregion) {
        const TRegionIndex index = SampleIndex();
        // Near Bordeaux: inside France but outside Île-de-France.
        const TRegion* region = index.RegionForPoint(TGeoPoint{44.84, -0.58});
        ASSERT_NE(region, nullptr);
        EXPECT_EQ(region->Name, "france");
    }

    TEST(Regions, PointOutsideAllCoverageIsNull) {
        const TRegionIndex index = SampleIndex();
        EXPECT_EQ(index.RegionForPoint(TGeoPoint{0.0, -40.0}), nullptr);  // mid-Atlantic
    }

    TEST(Regions, TileResolutionMatchesPoint) {
        const TRegionIndex index = SampleIndex();
        const TTile tile = TileOf(TGeoPoint{48.70, 2.10}, 0.05);
        const TRegion* region = index.RegionForTile(tile, 0.05);
        ASSERT_NE(region, nullptr);
        EXPECT_EQ(region->Name, "ile-de-france");
    }
} // namespace
