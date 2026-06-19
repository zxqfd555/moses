#pragma once

#include <cstdint>
#include <vector>

namespace NMoses {
    // A WGS84 coordinate. This is the fundamental geometry primitive shared by
    // every module (graph nodes, POIs, route polylines, API requests).
    struct TGeoPoint {
        double Lat = 0.0;
        double Lon = 0.0;

        bool operator==(const TGeoPoint& other) const = default;
    };

    // An axis-aligned latitude/longitude rectangle.
    struct TBoundingBox {
        double MinLat = 0.0;
        double MinLon = 0.0;
        double MaxLat = 0.0;
        double MaxLon = 0.0;

        bool Contains(const TGeoPoint& point) const;

        // Grow the box so it also contains `point` (and a little margin if asked).
        void Include(const TGeoPoint& point);

        // Push every edge outward by `meters`.
        void ExpandMeters(double meters);
    };

    // Integer tile index in a fixed-size lat/lon grid. The grid is what we use to
    // shard OSM downloads (one Overpass query + one cache file per tile) and as a
    // coarse spatial index for nearest-node lookups.
    struct TTile {
        int32_t X = 0;  // floor(lon / TileSizeDeg)
        int32_t Y = 0;  // floor(lat / TileSizeDeg)

        bool operator==(const TTile& other) const = default;
    };

    // Default tile edge in degrees (~2.2 km of latitude). Small enough to keep a
    // single Overpass query light, large enough to avoid too many requests.
    inline constexpr double DEFAULT_TILE_SIZE_DEG = 0.02;

    // Great-circle distance in meters between two coordinates (haversine).
    double HaversineMeters(const TGeoPoint& a, const TGeoPoint& b);

    // Shortest distance in meters from `p` to the segment [a, b]. Uses a local
    // equirectangular projection, which is accurate for the short segments we deal
    // with (graph edges, POI proximity, re-walk detection).
    double PointToSegmentMeters(const TGeoPoint& p, const TGeoPoint& a, const TGeoPoint& b);

    // Metres per degree of LATITUDE — a constant for the local equirectangular plane our
    // POI / re-walk geometry uses (value bit-identical to 6371000 * M_PI / 180).
    inline constexpr double METERS_PER_DEG_LAT = 6371000.0 * 3.14159265358979323846 / 180.0;

    // Metres per degree of LONGITUDE at `lat` (shrinks with cos(lat)).
    double MetersPerLon(double lat);

    // Projection of `p` onto segment [a, b] on the local plane: the clamped parameter t in
    // [0, 1] and the perpendicular distance in metres. `mPerLonA` = MetersPerLon(a.Lat),
    // passed in so a caller projecting many points against the same `a` hoists the cos().
    struct TSegmentProjection {
        double T = 0.0;
        double DistanceMeters = 0.0;
    };
    TSegmentProjection ProjectOntoSegment(const TGeoPoint& p, const TGeoPoint& a, const TGeoPoint& b,
                                          double mPerLonA);

    // Which tile a coordinate falls into.
    TTile TileOf(const TGeoPoint& point, double tileSizeDeg = DEFAULT_TILE_SIZE_DEG);

    // The lat/lon rectangle covered by a tile.
    TBoundingBox TileBounds(const TTile& tile, double tileSizeDeg = DEFAULT_TILE_SIZE_DEG);

    // Every tile overlapping a bounding box.
    std::vector<TTile> TilesForBox(const TBoundingBox& box, double tileSizeDeg = DEFAULT_TILE_SIZE_DEG);

    // Tiles a circular search region needs (used for loop routes: a loop of total
    // length L cannot stray more than ~L/2 from the start).
    std::vector<TTile> TilesForCircle(const TGeoPoint& center, double radiusMeters,
                                      double tileSizeDeg = DEFAULT_TILE_SIZE_DEG);

    // Tiles an elliptical search region needs (used for A->B routes: any point on a
    // route no longer than L satisfies dist(A) + dist(B) <= L, an ellipse with foci
    // A and B). `stringLengthMeters` is L.
    std::vector<TTile> TilesForEllipse(const TGeoPoint& focusA, const TGeoPoint& focusB,
                                       double stringLengthMeters,
                                       double tileSizeDeg = DEFAULT_TILE_SIZE_DEG);
} // namespace NMoses
