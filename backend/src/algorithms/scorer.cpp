#include "moses/algorithms/scorer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

#include "moses/util/proximity.h"

namespace NMoses {
    namespace {
        constexpr double M_PER_DEG_LAT = 6371000.0 * M_PI / 180.0;

        // Project p onto segment [a,b] on a local equirectangular plane. Returns the
        // clamped parameter t in [0,1] and the perpendicular distance in meters.
        // `mPerLonA` is the metres-per-degree-longitude at a.Lat, precomputed by the
        // caller once per vertex so the cos() isn't re-evaluated for every POI.
        struct TProjection {
            double T = 0.0;
            double DistanceMeters = 0.0;
        };

        TProjection ProjectOntoSegment(const TGeoPoint& p, const TGeoPoint& a, const TGeoPoint& b,
                                       double mPerLonA) {
            const double bx = (b.Lon - a.Lon) * mPerLonA;
            const double by = (b.Lat - a.Lat) * M_PER_DEG_LAT;
            const double px = (p.Lon - a.Lon) * mPerLonA;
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

        // Metres-per-degree-longitude at a given latitude (the per-vertex constant above).
        double MetersPerLon(double lat) {
            return M_PER_DEG_LAT * std::cos(lat * M_PI / 180.0);
        }

        // Cell coordinate / packed key for the POI grid (matches TProximityGrid's scheme).
        int32_t CellIndex(double v, double cellDeg) {
            return static_cast<int32_t>(std::floor(v / cellDeg));
        }
        int64_t PackCell(int32_t cx, int32_t cy) {
            return (static_cast<int64_t>(cx) << 32) ^ static_cast<uint32_t>(cy);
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
        BuildPoiGrid();
    }

    // Index every scored POI into a grid whose cell ~ the POI visit radius. Global index
    // [0, P) is Graph.Pois(), [P, P+E) is ExtraPlaces — so a later ascending-index scan
    // reproduces the original "all Graph.Pois() then all ExtraPlaces" order exactly.
    void TRouteScorer::BuildPoiGrid() {
        GraphPoiCount = Graph.Pois().size();
        PoiCellDeg = std::max(0.00005, Config.PoiVisitRadiusMeters / M_PER_DEG_LAT);
        const auto add = [&](const TGeoPoint& loc, uint32_t globalIndex) {
            PoiCells[PackCell(CellIndex(loc.Lon, PoiCellDeg), CellIndex(loc.Lat, PoiCellDeg))]
                .push_back(globalIndex);
        };
        for (size_t i = 0; i < Graph.Pois().size(); ++i) {
            add(Graph.Pois()[i].Location, static_cast<uint32_t>(i));
        }
        for (size_t j = 0; j < ExtraPlaces.size(); ++j) {
            add(ExtraPlaces[j].Location, static_cast<uint32_t>(GraphPoiCount + j));
        }
    }

    const TPoi& TRouteScorer::PoiByGlobalIndex(uint32_t globalIndex) const {
        return globalIndex < GraphPoiCount ? Graph.Pois()[globalIndex]
                                           : ExtraPlaces[globalIndex - GraphPoiCount];
    }

    std::vector<uint32_t> TRouteScorer::NearbyPoiIndices(const std::vector<TGeoPoint>& polyline,
                                                         double radiusMeters) const {
        const double cellMeters = PoiCellDeg * M_PER_DEG_LAT;
        const double step = cellMeters;  // sample segments at one cell apart
        // A POI within `radius` of the route is within `radius + step/2` of some sample,
        // so this many cells out is a guaranteed superset (exact distance checked later).
        const int reach =
            std::max(1, static_cast<int>(std::ceil((radiusMeters + step * 0.5) / cellMeters)));

        std::unordered_set<uint32_t> seen;
        std::vector<uint32_t> out;
        const auto addBlock = [&](const TGeoPoint& p) {
            const int32_t cx = CellIndex(p.Lon, PoiCellDeg);
            const int32_t cy = CellIndex(p.Lat, PoiCellDeg);
            for (int dy = -reach; dy <= reach; ++dy) {
                for (int dx = -reach; dx <= reach; ++dx) {
                    auto it = PoiCells.find(PackCell(cx + dx, cy + dy));
                    if (it == PoiCells.end()) {
                        continue;
                    }
                    for (uint32_t gi : it->second) {
                        if (seen.insert(gi).second) {
                            out.push_back(gi);
                        }
                    }
                }
            }
        };
        // Walk the polyline, sampling each segment so even a long edge can't slip a cell.
        for (size_t i = 0; i + 1 < polyline.size(); ++i) {
            const TGeoPoint& a = polyline[i];
            const TGeoPoint& b = polyline[i + 1];
            const int steps = std::max(1, static_cast<int>(HaversineMeters(a, b) / step));
            for (int s = 0; s <= steps; ++s) {
                const double t = static_cast<double>(s) / steps;
                addBlock(TGeoPoint{a.Lat + (b.Lat - a.Lat) * t, a.Lon + (b.Lon - a.Lon) * t});
            }
        }
        std::sort(out.begin(), out.end());  // ascending global index == original scan order
        return out;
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

        // Precompute cumulative arc length and metres-per-degree-longitude at each
        // polyline vertex (the latter so projection skips a cos() per POI per segment).
        std::vector<double> cumLength(polyline.size(), 0.0);
        std::vector<double> mPerLon(polyline.size(), 0.0);
        mPerLon[0] = MetersPerLon(polyline[0].Lat);
        for (size_t i = 1; i < polyline.size(); ++i) {
            cumLength[i] = cumLength[i - 1] + HaversineMeters(polyline[i - 1], polyline[i]);
            mPerLon[i] = MetersPerLon(polyline[i].Lat);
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
                const TProjection pr =
                    ProjectOntoSegment(poi.Location, polyline[i], polyline[i + 1], mPerLon[i]);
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

        // Only POIs near the route can matter: gather them from the grid (a conservative
        // superset, in original scan order) instead of scanning every POI in the graph.
        for (uint32_t gi : NearbyPoiIndices(polyline, Config.PoiVisitRadiusMeters)) {
            consider(PoiByGlobalIndex(gi));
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
