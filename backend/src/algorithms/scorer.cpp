#include "moses/algorithms/scorer.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "moses/util/proximity.h"

namespace NMoses {
    namespace {
        // Project p onto segment [a,b] on a local equirectangular plane. Returns the
        // clamped parameter t in [0,1] and the perpendicular distance in meters.
        struct TProjection {
            double T = 0.0;
            double DistanceMeters = 0.0;
        };

        TProjection ProjectOntoSegment(const TGeoPoint& p, const TGeoPoint& a, const TGeoPoint& b) {
            constexpr double M_PER_DEG_LAT = 6371000.0 * M_PI / 180.0;
            const double mPerLon = M_PER_DEG_LAT * std::cos(a.Lat * M_PI / 180.0);

            const double bx = (b.Lon - a.Lon) * mPerLon;
            const double by = (b.Lat - a.Lat) * M_PER_DEG_LAT;
            const double px = (p.Lon - a.Lon) * mPerLon;
            const double py = (p.Lat - a.Lat) * M_PER_DEG_LAT;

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
    } // namespace

    std::vector<TPoi> FindPoisAlongPolyline(const std::vector<TGeoPoint>& polyline,
                                            const std::vector<TPoi>& candidates,
                                            double radiusMeters) {
        std::vector<TPoi> found;
        if (polyline.size() < 2) {
            return found;
        }
        for (const TPoi& poi : candidates) {
            double best = std::numeric_limits<double>::infinity();
            for (size_t i = 0; i + 1 < polyline.size(); ++i) {
                best = std::min(best, PointToSegmentMeters(poi.Location, polyline[i], polyline[i + 1]));
                if (best <= radiusMeters) {
                    break;  // already close enough; no need to scan further
                }
            }
            if (best <= radiusMeters) {
                found.push_back(poi);
            }
        }
        return found;
    }

    TRouteScorer::TRouteScorer(const TGraph& graph, const TScoringConfig& config,
                               std::vector<TPoi> extraPlaces)
        : Graph(graph)
        , Config(config)
        , ExtraPlaces(std::move(extraPlaces))
    {
    }

    double TRouteScorer::ScorePerMeter(const std::vector<TGeoPoint>& polyline,
                                       const std::vector<uint32_t>& nodePath,
                                       double& outLength, double& outForest) const {
        // Cell size tracks the re-walk radius so the proximity grid is well-shaped.
        const double cellDeg =
            std::max(0.00005, Config.RewalkRadiusMeters / (6371000.0 * M_PI / 180.0));
        TProximityGrid covered(cellDeg);
        const double sampleStep = std::max(2.0, Config.RewalkRadiusMeters / 2.0);

        double total = 0.0;
        outLength = 0.0;
        outForest = 0.0;

        for (size_t i = 0; i + 1 < nodePath.size(); ++i) {
            const TGeoPoint& a = polyline[i];
            const TGeoPoint& b = polyline[i + 1];
            const double length = HaversineMeters(a, b);
            outLength += length;

            // Edge metadata (kind + attributes); fall back to Unknown if missing.
            EWayKind kind = EWayKind::Unknown;
            TWayAttributes attrs;
            if (auto edge = Graph.EdgeBetween(nodePath[i], nodePath[i + 1])) {
                kind = edge->Kind;
                attrs = edge->Attrs;
            }

            // Re-walk test: is this segment's midpoint near ground we already cover?
            const TGeoPoint mid{(a.Lat + b.Lat) / 2.0, (a.Lon + b.Lon) / 2.0};
            const bool rewalked =
                !covered.Empty() && covered.AnyWithin(mid, Config.RewalkRadiusMeters);

            const double perMeter = Config.PerMeterScore(kind, attrs);
            total += perMeter * length * (rewalked ? Config.RewalkScoreMultiplier : 1.0);

            if (attrs.InForest) {
                outForest += length;
            }

            // Mark this segment as covered (densified so later passes are detected).
            const int steps = std::max(1, static_cast<int>(length / sampleStep));
            for (int s = 0; s <= steps; ++s) {
                const double t = static_cast<double>(s) / steps;
                covered.Add(TGeoPoint{a.Lat + (b.Lat - a.Lat) * t, a.Lon + (b.Lon - a.Lon) * t});
            }
        }
        return total;
    }

    std::vector<TPoi> TRouteScorer::ScorePois(const std::vector<TGeoPoint>& polyline,
                                              double& outPoiScore) const {
        outPoiScore = 0.0;
        if (polyline.size() < 2) {
            return {};
        }

        // Precompute cumulative arc length at each polyline vertex.
        std::vector<double> cumLength(polyline.size(), 0.0);
        for (size_t i = 1; i < polyline.size(); ++i) {
            cumLength[i] = cumLength[i - 1] + HaversineMeters(polyline[i - 1], polyline[i]);
        }

        struct TVisit {
            const TPoi* Poi;
            double Arc;  // distance along the route where the POI is closest
        };
        std::vector<TVisit> visits;

        auto consider = [&](const TPoi& poi) {
            double bestDist = std::numeric_limits<double>::infinity();
            double bestArc = 0.0;
            for (size_t i = 0; i + 1 < polyline.size(); ++i) {
                const TProjection pr = ProjectOntoSegment(poi.Location, polyline[i], polyline[i + 1]);
                if (pr.DistanceMeters < bestDist) {
                    bestDist = pr.DistanceMeters;
                    const double segLen = cumLength[i + 1] - cumLength[i];
                    bestArc = cumLength[i] + pr.T * segLen;
                }
            }
            if (bestDist <= Config.PoiVisitRadiusMeters) {
                visits.push_back({&poi, bestArc});
            }
        };

        for (const TPoi& poi : Graph.Pois()) {
            consider(poi);
        }
        for (const TPoi& poi : ExtraPlaces) {
            consider(poi);
        }

        // Apply bonuses in route order so spacing caps work.
        std::sort(visits.begin(), visits.end(),
                  [](const TVisit& l, const TVisit& r) { return l.Arc < r.Arc; });

        bool haveWater = false, haveBeach = false, haveChurch = false;
        double lastWaterArc = 0.0, lastBeachArc = 0.0, lastChurchArc = 0.0;
        std::vector<TPoi> counted;

        for (const TVisit& v : visits) {
            const TPoi& poi = *v.Poi;
            // A capped kind only scores again after the required spacing.
            if (poi.Kind == EPoiKind::DrinkingWater) {
                if (haveWater && v.Arc - lastWaterArc < Config.DrinkingWaterMinSpacingMeters) {
                    continue;
                }
                haveWater = true;
                lastWaterArc = v.Arc;
            } else if (poi.Kind == EPoiKind::Beach) {
                if (haveBeach && v.Arc - lastBeachArc < Config.BeachMinSpacingMeters) {
                    continue;
                }
                haveBeach = true;
                lastBeachArc = v.Arc;
            } else if (poi.Kind == EPoiKind::Church) {
                if (haveChurch && v.Arc - lastChurchArc < Config.ChurchMinSpacingMeters) {
                    continue;
                }
                haveChurch = true;
                lastChurchArc = v.Arc;
            }
            // Extra places carry their own (possibly negative) bonus; everything else
            // uses the kind bonus plus the Wikipedia / church adjustments.
            const double bonus =
                poi.OverrideBonus.has_value() ? *poi.OverrideBonus : Config.PoiBonus(poi);
            outPoiScore += bonus;
            counted.push_back(poi);
        }
        return counted;
    }

    TScoredRoute TRouteScorer::Score(const std::vector<uint32_t>& nodePath) const {
        TScoredRoute result;
        result.Polyline.reserve(nodePath.size());
        for (uint32_t node : nodePath) {
            result.Polyline.push_back(Graph.NodeLocation(node));
        }

        result.PerMeterScore =
            ScorePerMeter(result.Polyline, nodePath, result.LengthMeters, result.ForestMeters);
        result.VisitedPois = ScorePois(result.Polyline, result.PoiScore);
        result.Score = result.PerMeterScore + result.PoiScore;
        return result;
    }

    TRoute TRouteScorer::ToRoute(const TScoredRoute& scored) {
        TRoute route;
        route.Polyline = scored.Polyline;
        route.LengthMeters = scored.LengthMeters;
        route.ForestMeters = scored.ForestMeters;
        route.Score = scored.Score;
        route.VisitedPois = scored.VisitedPois;
        return route;
    }
} // namespace NMoses
