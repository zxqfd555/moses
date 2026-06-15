#include <gtest/gtest.h>

#include <algorithm>

#include "moses/util/geo.h"

using namespace NMoses;

namespace {
    // A degree of latitude is ~111.32 km everywhere.
    TEST(Geo, HaversineOneDegreeLatitude) {
        const double d = HaversineMeters(TGeoPoint{48.0, 2.0}, TGeoPoint{49.0, 2.0});
        EXPECT_NEAR(d, 111195.0, 500.0) << "one degree of latitude should be ~111 km";
    }

    TEST(Geo, HaversineSamePointIsZero) {
        EXPECT_DOUBLE_EQ(HaversineMeters(TGeoPoint{48.5, 2.3}, TGeoPoint{48.5, 2.3}), 0.0);
    }

    // A known short distance in Paris: Louvre to Notre-Dame is ~1.6 km.
    TEST(Geo, HaversineParisLandmarks) {
        const double d = HaversineMeters(TGeoPoint{48.8606, 2.3376}, TGeoPoint{48.8530, 2.3499});
        EXPECT_NEAR(d, 1230.0, 150.0);
    }

    TEST(Geo, PointToSegmentEndpoints) {
        const TGeoPoint a{48.0, 2.0};
        const TGeoPoint b{48.0, 2.01};
        // A point exactly on an endpoint has distance ~0.
        EXPECT_NEAR(PointToSegmentMeters(a, a, b), 0.0, 1e-6);
        EXPECT_NEAR(PointToSegmentMeters(b, a, b), 0.0, 1e-6);
    }

    TEST(Geo, PointToSegmentPerpendicular) {
        // Segment runs east-west along lat 48.0; the query point sits one lat-step
        // north of its midpoint. Distance should be that north offset in meters.
        const TGeoPoint a{48.0, 2.0};
        const TGeoPoint b{48.0, 2.02};
        const TGeoPoint p{48.001, 2.01};
        const double expected = HaversineMeters(TGeoPoint{48.0, 2.01}, p);
        EXPECT_NEAR(PointToSegmentMeters(p, a, b), expected, 1.0);
    }

    TEST(Geo, PointToSegmentDegenerate) {
        const TGeoPoint a{48.0, 2.0};
        const TGeoPoint p{48.0, 2.001};
        // Zero-length segment falls back to point distance (equirectangular vs
        // haversine differ only at the sub-millimeter level here).
        EXPECT_NEAR(PointToSegmentMeters(p, a, a), HaversineMeters(p, a), 1e-3);
    }

    TEST(Geo, TileRoundTrip) {
        const TGeoPoint p{48.701, 2.131};
        const TTile tile = TileOf(p);
        const TBoundingBox bounds = TileBounds(tile);
        EXPECT_TRUE(bounds.Contains(p)) << "a point must lie inside its own tile";
    }

    TEST(Geo, TilesForBoxCoversCorners) {
        const TBoundingBox box{48.80, 2.30, 48.86, 2.40};
        const std::vector<TTile> tiles = TilesForBox(box);
        const TTile lo = TileOf(TGeoPoint{box.MinLat, box.MinLon});
        const TTile hi = TileOf(TGeoPoint{box.MaxLat, box.MaxLon});
        EXPECT_NE(std::find(tiles.begin(), tiles.end(), lo), tiles.end());
        EXPECT_NE(std::find(tiles.begin(), tiles.end(), hi), tiles.end());
    }

    TEST(Geo, TilesForCircleContainsCenterTile) {
        const TGeoPoint center{48.7, 2.13};
        const std::vector<TTile> tiles = TilesForCircle(center, 3000.0);
        EXPECT_FALSE(tiles.empty());
        EXPECT_NE(std::find(tiles.begin(), tiles.end(), TileOf(center)), tiles.end());
        // A 3 km circle around a 2 km tile must touch several tiles.
        EXPECT_GE(tiles.size(), 4u);
    }

    TEST(Geo, TilesForEllipseContainsFocusTiles) {
        const TGeoPoint a{48.70, 2.10};
        const TGeoPoint b{48.74, 2.20};
        const double straight = HaversineMeters(a, b);
        // String length comfortably above the focus separation: both foci qualify.
        const std::vector<TTile> tiles = TilesForEllipse(a, b, straight * 1.5);
        EXPECT_NE(std::find(tiles.begin(), tiles.end(), TileOf(a)), tiles.end());
        EXPECT_NE(std::find(tiles.begin(), tiles.end(), TileOf(b)), tiles.end());
    }

    TEST(Geo, TilesForEllipseExcludesFarTiles) {
        const TGeoPoint a{48.70, 2.10};
        const TGeoPoint b{48.70, 2.12};
        // String length barely above the focus separation: the region is a thin
        // sliver, so a tile far to the north must be excluded.
        const std::vector<TTile> tiles = TilesForEllipse(a, b, HaversineMeters(a, b) + 200.0);
        const TTile far = TileOf(TGeoPoint{48.90, 2.11});
        EXPECT_EQ(std::find(tiles.begin(), tiles.end(), far), tiles.end());
    }
} // namespace
