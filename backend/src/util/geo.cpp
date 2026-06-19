#include "moses/util/geo.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace NMoses {
    namespace {
        constexpr double EARTH_RADIUS_M = 6371000.0;
        constexpr double DEG_TO_RAD = M_PI / 180.0;
        // METERS_PER_DEG_LAT lives in the header now (NMoses::METERS_PER_DEG_LAT) — same
        // value (6371000 * M_PI / 180), shared with the scorer and the graph POI-attach build.

        double ToRad(double deg) {
            return deg * DEG_TO_RAD;
        }

        // Meters per degree of longitude shrinks with latitude.
        double MetersPerDegLon(double latDeg) {
            return METERS_PER_DEG_LAT * std::cos(ToRad(latDeg));
        }
    } // namespace

    bool TBoundingBox::Contains(const TGeoPoint& point) const {
        return point.Lat >= MinLat && point.Lat <= MaxLat &&
               point.Lon >= MinLon && point.Lon <= MaxLon;
    }

    void TBoundingBox::Include(const TGeoPoint& point) {
        MinLat = std::min(MinLat, point.Lat);
        MaxLat = std::max(MaxLat, point.Lat);
        MinLon = std::min(MinLon, point.Lon);
        MaxLon = std::max(MaxLon, point.Lon);
    }

    void TBoundingBox::ExpandMeters(double meters) {
        const double latPad = meters / METERS_PER_DEG_LAT;
        // Use the latitude closest to the equator within the box for the longitude
        // padding, so the padding is large enough across the whole box.
        const double refLat = std::min(std::abs(MinLat), std::abs(MaxLat));
        const double lonPad = meters / std::max(1.0, MetersPerDegLon(refLat));
        MinLat -= latPad;
        MaxLat += latPad;
        MinLon -= lonPad;
        MaxLon += lonPad;
    }

    double HaversineMeters(const TGeoPoint& a, const TGeoPoint& b) {
        const double dLat = ToRad(b.Lat - a.Lat);
        const double dLon = ToRad(b.Lon - a.Lon);
        const double lat1 = ToRad(a.Lat);
        const double lat2 = ToRad(b.Lat);

        const double sinDLat = std::sin(dLat / 2.0);
        const double sinDLon = std::sin(dLon / 2.0);
        const double h = sinDLat * sinDLat + std::cos(lat1) * std::cos(lat2) * sinDLon * sinDLon;
        return 2.0 * EARTH_RADIUS_M * std::asin(std::min(1.0, std::sqrt(h)));
    }

    double PointToSegmentMeters(const TGeoPoint& p, const TGeoPoint& a, const TGeoPoint& b) {
        // Project onto a local plane centred at `a`, with axes in meters. Accurate
        // for the short distances we measure (a few hundred meters at most).
        const double refLat = a.Lat;
        const double mPerLon = MetersPerDegLon(refLat);

        const double ax = 0.0, ay = 0.0;
        const double bx = (b.Lon - a.Lon) * mPerLon;
        const double by = (b.Lat - a.Lat) * METERS_PER_DEG_LAT;
        const double px = (p.Lon - a.Lon) * mPerLon;
        const double py = (p.Lat - a.Lat) * METERS_PER_DEG_LAT;

        const double dx = bx - ax;
        const double dy = by - ay;
        const double segLenSq = dx * dx + dy * dy;
        if (segLenSq <= 0.0) {
            // Degenerate segment: distance to the single point.
            return std::sqrt(px * px + py * py);
        }
        // Clamp the projection parameter to [0, 1] to stay within the segment.
        double t = (px * dx + py * dy) / segLenSq;
        t = std::clamp(t, 0.0, 1.0);
        const double cx = ax + t * dx;
        const double cy = ay + t * dy;
        const double ex = px - cx;
        const double ey = py - cy;
        return std::sqrt(ex * ex + ey * ey);
    }

    double MetersPerLon(double lat) {
        return METERS_PER_DEG_LAT * std::cos(lat * M_PI / 180.0);
    }

    TSegmentProjection ProjectOntoSegment(const TGeoPoint& p, const TGeoPoint& a, const TGeoPoint& b,
                                          double mPerLonA) {
        const double bx = (b.Lon - a.Lon) * mPerLonA;
        const double by = (b.Lat - a.Lat) * METERS_PER_DEG_LAT;
        const double px = (p.Lon - a.Lon) * mPerLonA;
        const double py = (p.Lat - a.Lat) * METERS_PER_DEG_LAT;

        const double segLenSq = bx * bx + by * by;
        double t = 0.0;
        if (segLenSq > 0.0) {
            t = std::clamp((px * bx + py * by) / segLenSq, 0.0, 1.0);
        }
        const double cx = t * bx;
        const double cy = t * by;
        const double dist = std::sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy));
        return {t, dist};
    }

    TTile TileOf(const TGeoPoint& point, double tileSizeDeg) {
        return TTile{
            static_cast<int32_t>(std::floor(point.Lon / tileSizeDeg)),
            static_cast<int32_t>(std::floor(point.Lat / tileSizeDeg)),
        };
    }

    TBoundingBox TileBounds(const TTile& tile, double tileSizeDeg) {
        return TBoundingBox{
            tile.Y * tileSizeDeg,
            tile.X * tileSizeDeg,
            (tile.Y + 1) * tileSizeDeg,
            (tile.X + 1) * tileSizeDeg,
        };
    }

    std::vector<TTile> TilesForBox(const TBoundingBox& box, double tileSizeDeg) {
        std::vector<TTile> tiles;
        const TTile lo = TileOf(TGeoPoint{box.MinLat, box.MinLon}, tileSizeDeg);
        const TTile hi = TileOf(TGeoPoint{box.MaxLat, box.MaxLon}, tileSizeDeg);
        for (int32_t y = lo.Y; y <= hi.Y; ++y) {
            for (int32_t x = lo.X; x <= hi.X; ++x) {
                tiles.push_back(TTile{x, y});
            }
        }
        return tiles;
    }

    namespace {
        // The four corners of a tile, used to test a tile against a region.
        std::array<TGeoPoint, 4> TileCorners(const TTile& tile, double tileSizeDeg) {
            const TBoundingBox b = TileBounds(tile, tileSizeDeg);
            return {
                TGeoPoint{b.MinLat, b.MinLon},
                TGeoPoint{b.MinLat, b.MaxLon},
                TGeoPoint{b.MaxLat, b.MinLon},
                TGeoPoint{b.MaxLat, b.MaxLon},
            };
        }
    } // namespace

    std::vector<TTile> TilesForCircle(const TGeoPoint& center, double radiusMeters, double tileSizeDeg) {
        TBoundingBox box{center.Lat, center.Lon, center.Lat, center.Lon};
        box.ExpandMeters(radiusMeters);

        std::vector<TTile> tiles;
        for (const TTile& tile : TilesForBox(box, tileSizeDeg)) {
            // Keep a tile if any corner (or the centre itself) is within radius.
            // This trims corner tiles the bounding box would otherwise include.
            const TBoundingBox b = TileBounds(tile, tileSizeDeg);
            const bool centerInside = b.Contains(center);
            bool keep = centerInside;
            for (const TGeoPoint& corner : TileCorners(tile, tileSizeDeg)) {
                if (HaversineMeters(center, corner) <= radiusMeters) {
                    keep = true;
                    break;
                }
            }
            if (keep) {
                tiles.push_back(tile);
            }
        }
        return tiles;
    }

    std::vector<TTile> TilesForEllipse(const TGeoPoint& focusA, const TGeoPoint& focusB,
                                       double stringLengthMeters, double tileSizeDeg) {
        // Bound the ellipse: it is contained in the box around both foci expanded by
        // the string length (a generous but safe envelope).
        TBoundingBox box{
            std::min(focusA.Lat, focusB.Lat), std::min(focusA.Lon, focusB.Lon),
            std::max(focusA.Lat, focusB.Lat), std::max(focusA.Lon, focusB.Lon),
        };
        box.ExpandMeters(stringLengthMeters);

        std::vector<TTile> tiles;
        for (const TTile& tile : TilesForBox(box, tileSizeDeg)) {
            // Keep the tile if any corner satisfies the ellipse condition
            // dist(A) + dist(B) <= stringLength.
            for (const TGeoPoint& corner : TileCorners(tile, tileSizeDeg)) {
                if (HaversineMeters(corner, focusA) + HaversineMeters(corner, focusB) <= stringLengthMeters) {
                    tiles.push_back(tile);
                    break;
                }
            }
        }
        return tiles;
    }
} // namespace NMoses
