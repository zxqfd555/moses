#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "moses/solver/scoring_config.h"
#include "moses/formats/poi.h"
#include "moses/formats/route.h"
#include "moses/graph/graph.h"

namespace NMoses {
    // The authoritative score of a route, plus the pieces that produced it.
    struct TScoredRoute {
        double Score = 0.0;
        double PerMeterScore = 0.0;
        double PoiScore = 0.0;
        double LengthMeters = 0.0;
        double ForestMeters = 0.0;  // length running through forest/wood
        std::vector<TGeoPoint> Polyline;
        std::vector<TPoi> VisitedPois;
    };

    // Every POI from `candidates` whose location lies within `radiusMeters` of the
    // route polyline. Used to annotate a finished route with amenities (water,
    // toilets, picnic tables) regardless of any scoring caps.
    std::vector<TPoi> FindPoisAlongPolyline(const std::vector<TGeoPoint>& polyline,
                                            const std::vector<TPoi>& candidates,
                                            double radiusMeters);

    // Scores a route given as a sequence of graph node indices. Implements the full
    // scoring rules: additive per-meter weights, re-walk zeroing (meters within the
    // re-walk radius of already-covered ground earn the re-walk multiplier), POI
    // bonuses with per-kind spacing caps, and extra "places" with explicit (and
    // possibly negative) bonuses.
    class TRouteScorer {
    public:
        TRouteScorer(const TGraph& graph, const TScoringConfig& config,
                     std::vector<TPoi> extraPlaces = {});

        TScoredRoute Score(const std::vector<uint32_t>& nodePath) const;

        // Convert a scored result into the user-facing route type.
        static TRoute ToRoute(const TScoredRoute& scored);

        // The weights this scorer uses (solvers need them to bias path search).
        const TScoringConfig& GetConfig() const { return Config; }

        // User-managed extra places (so the incremental scorer can index the same POIs).
        const std::vector<TPoi>& GetExtraPlaces() const { return ExtraPlaces; }

    private:
        const TGraph& Graph;
        const TScoringConfig& Config;
        std::vector<TPoi> ExtraPlaces;

        // Spatial index over the scored POIs (Graph.Pois() at global indices
        // [0, P), then ExtraPlaces at [P, P+E)), built once in the constructor. It lets
        // ScorePois test only POIs near the route instead of every POI in the graph —
        // the dominant cost otherwise.
        double PoiCellDeg = 0.0;
        std::unordered_map<int64_t, std::vector<uint32_t>> PoiCells;  // cell -> global indices
        size_t GraphPoiCount = 0;                                     // == P (split point)

        void BuildPoiGrid();
        const TPoi& PoiByGlobalIndex(uint32_t globalIndex) const;
        // Global indices of POIs that could lie within `radiusMeters` of the polyline
        // (a conservative superset — exact distance is still checked by the caller),
        // returned in ascending index order so scoring order matches a full scan.
        std::vector<uint32_t> NearbyPoiIndices(const std::vector<TGeoPoint>& polyline,
                                               double radiusMeters) const;

        double ScorePerMeter(const std::vector<TGeoPoint>& polyline,
                             const std::vector<uint32_t>& nodePath, double& outLength,
                             double& outForest) const;
        std::vector<TPoi> ScorePois(const std::vector<TGeoPoint>& polyline,
                                    const std::vector<uint32_t>& nodePath, double& outPoiScore) const;
    };
} // namespace NMoses
