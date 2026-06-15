#include <gtest/gtest.h>

#include "moses/graph/regions.h"

using namespace NMoses;

namespace {
    TEST(Regions, RegistryNonEmptyIdfFirst) {
        const auto& regions = KnownRegions();
        ASSERT_FALSE(regions.empty());
        EXPECT_EQ(regions.front().Name, "ile-de-france");
        EXPECT_NE(regions.front().Url.find(".osm.pbf"), std::string::npos);
    }

    TEST(Regions, ParisTileResolvesToIleDeFrance) {
        // A tile over central Paris / Chevreuse.
        const TTile tile = TileOf(TGeoPoint{48.70, 2.10}, 0.05);
        const TRegion* region = RegionForTile(tile, 0.05);
        ASSERT_NE(region, nullptr);
        EXPECT_EQ(region->Name, "ile-de-france");
    }

    TEST(Regions, FarAwayTileHasNoRegion) {
        // Near Marseille — outside every region we currently know.
        const TTile tile = TileOf(TGeoPoint{43.30, 5.40}, 0.05);
        EXPECT_EQ(RegionForTile(tile, 0.05), nullptr);
    }
} // namespace
