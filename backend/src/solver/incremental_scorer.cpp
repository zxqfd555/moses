#include "moses/solver/incremental_scorer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace NMoses {
    namespace {
        // MetersPerLon / ProjectOntoSegment / METERS_PER_DEG_LAT now live in util/geo (shared
        // with the scorer and the graph POI-attach build for bit-identical distances/arcs).
        constexpr double M_PER_DEG_LAT = METERS_PER_DEG_LAT;

        int32_t CellIndex(double v, double cellDeg) {
            return static_cast<int32_t>(std::floor(v / cellDeg));
        }
        int64_t PackCell(int32_t cx, int32_t cy) {
            return (static_cast<int64_t>(cx) << 32) ^ static_cast<uint32_t>(cy);
        }
    } // namespace

    // ---- coverage grid (journalled, matches TProximityGrid's maths) ----
    int32_t TIncrementalScorer::TGrid::Cell(double v) const {
        return static_cast<int32_t>(std::floor(v / CellDeg));
    }
    int64_t TIncrementalScorer::TGrid::Key(const TGeoPoint& p) const {
        return (static_cast<int64_t>(Cell(p.Lon)) << 32) ^ static_cast<uint32_t>(Cell(p.Lat));
    }
    void TIncrementalScorer::TGrid::Add(const TGeoPoint& p) {
        const int64_t key = Key(p);
        Cells[key].push_back(p);
        Journal.push_back(key);
        ++Points;
    }
    void TIncrementalScorer::TGrid::RollbackTo(size_t mark) {
        while (Journal.size() > mark) {
            Cells[Journal.back()].pop_back();
            Journal.pop_back();
            --Points;
        }
    }
    bool TIncrementalScorer::TGrid::AnyWithin(const TGeoPoint& p, double meters) const {
        const int32_t cx = Cell(p.Lon);
        const int32_t cy = Cell(p.Lat);
        const int32_t reach = static_cast<int32_t>(meters / (CellDeg * M_PER_DEG_LAT)) + 1;
        for (int32_t dy = -reach; dy <= reach; ++dy) {
            for (int32_t dx = -reach; dx <= reach; ++dx) {
                auto it = Cells.find(PackCell(cx + dx, cy + dy));
                if (it == Cells.end()) {
                    continue;
                }
                for (const TGeoPoint& q : it->second) {
                    if (HaversineMeters(p, q) <= meters) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    // ---- scorer ----
    TIncrementalScorer::TIncrementalScorer(const TGraph& graph, const TScoringConfig& config,
                                           std::vector<TPoi> extraPlaces)
        : Graph(graph), Config(config), ExtraPlaces(std::move(extraPlaces)) {
        Covered_.CellDeg = std::max(0.00005, Config.RewalkRadiusMeters / M_PER_DEG_LAT);
        PoiCellDeg = std::max(0.00005, Config.PoiVisitRadiusMeters / M_PER_DEG_LAT);
        GraphPoiCount = Graph.Pois().size();
        const auto add = [&](const TGeoPoint& loc, uint32_t gi) {
            PoiCells[PackCell(CellIndex(loc.Lon, PoiCellDeg), CellIndex(loc.Lat, PoiCellDeg))]
                .push_back(gi);
        };
        for (size_t i = 0; i < Graph.Pois().size(); ++i) {
            add(Graph.Pois()[i].Location, static_cast<uint32_t>(i));
        }
        for (size_t j = 0; j < ExtraPlaces.size(); ++j) {
            add(ExtraPlaces[j].Location, static_cast<uint32_t>(GraphPoiCount + j));
        }
    }

    const TPoi& TIncrementalScorer::PoiByGlobalIndex(uint32_t gi) const {
        return gi < GraphPoiCount ? Graph.Pois()[gi] : ExtraPlaces[gi - GraphPoiCount];
    }

    void TIncrementalScorer::Reset() {
        Covered_.Cells.clear();
        Covered_.Journal.clear();
        Covered_.Points = 0;
        PerMeter_ = Length_ = Forest_ = RunningCum_ = 0.0;
        Pois_.clear();
        PoiUndo_.clear();
        Checkpoints_.clear();
    }

    // Global POI indices near a leg's polyline (conservative superset, same scheme as the
    // scorer's NearbyPoiIndices), ascending unique.
    std::vector<uint32_t> TIncrementalScorer::NearbyPoiIndices(
        const std::vector<TGeoPoint>& polyline) const {
        const double cellMeters = PoiCellDeg * M_PER_DEG_LAT;
        const double step = cellMeters;
        const int reach = std::max(
            1, static_cast<int>(std::ceil((Config.PoiVisitRadiusMeters + step * 0.5) / cellMeters)));
        std::vector<uint32_t> out;
        for (size_t i = 0; i + 1 < polyline.size(); ++i) {
            const TGeoPoint& a = polyline[i];
            const TGeoPoint& b = polyline[i + 1];
            const int steps = std::max(1, static_cast<int>(HaversineMeters(a, b) / step));
            for (int s = 0; s <= steps; ++s) {
                const double t = static_cast<double>(s) / steps;
                const TGeoPoint p{a.Lat + (b.Lat - a.Lat) * t, a.Lon + (b.Lon - a.Lon) * t};
                const int32_t cx = CellIndex(p.Lon, PoiCellDeg);
                const int32_t cy = CellIndex(p.Lat, PoiCellDeg);
                for (int dy = -reach; dy <= reach; ++dy) {
                    for (int dx = -reach; dx <= reach; ++dx) {
                        auto it = PoiCells.find(PackCell(cx + dx, cy + dy));
                        if (it != PoiCells.end()) {
                            out.insert(out.end(), it->second.begin(), it->second.end());
                        }
                    }
                }
            }
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }

    void TIncrementalScorer::UpdatePoi(uint32_t gi, double dist, double arc) {
        auto it = Pois_.find(gi);
        if (it == Pois_.end()) {
            PoiUndo_.push_back({gi, false, {0.0, 0.0}});
            Pois_.emplace(gi, TPoiState{dist, arc});
        } else if (dist < it->second.Dist) {
            PoiUndo_.push_back({gi, true, it->second});
            it->second = {dist, arc};
        }
    }

    void TIncrementalScorer::PushLeg(const std::vector<uint32_t>& legNodes) {
        Checkpoints_.push_back({Covered_.Mark(), PerMeter_, Length_, Forest_, RunningCum_,
                                PoiUndo_.size()});
        if (legNodes.size() < 2) {
            return;
        }
        const double sampleStep = std::max(2.0, Config.RewalkRadiusMeters / 2.0);

        // Vertex data for this leg; legCum continues the global running sum so arc maths
        // match the from-scratch single cumulative pass.
        std::vector<TGeoPoint> loc(legNodes.size());
        std::vector<double> mPerLon(legNodes.size());
        std::vector<double> legCum(legNodes.size());
        for (size_t k = 0; k < legNodes.size(); ++k) {
            loc[k] = Graph.NodeLocation(legNodes[k]);
            mPerLon[k] = MetersPerLon(loc[k].Lat);
        }

        // --- per-meter pass (re-walk grid + accumulators) ---
        for (size_t j = 0; j + 1 < legNodes.size(); ++j) {
            const TGeoPoint& a = loc[j];
            const TGeoPoint& b = loc[j + 1];
            const double length = HaversineMeters(a, b);
            legCum[j] = Length_;
            EWayKind kind = EWayKind::Unknown;
            TWayAttributes attrs;
            uint32_t attachStart = 0, attachCount = 0;
            if (auto edge = Graph.EdgeBetween(legNodes[j], legNodes[j + 1])) {
                kind = edge->Kind;
                attrs = edge->Attrs;
                attachStart = edge->PoiAttachStart;
                attachCount = edge->PoiAttachCount;
            }
            const TGeoPoint mid{(a.Lat + b.Lat) / 2.0, (a.Lon + b.Lon) / 2.0};
            const bool rewalked =
                !Covered_.Empty() && Covered_.AnyWithin(mid, Config.RewalkRadiusMeters);
            PerMeter_ += Config.PerMeterScore(kind, attrs) * length *
                         (rewalked ? Config.RewalkScoreMultiplier : 1.0);
            if (attrs.InForest) {
                Forest_ += length;
            }
            const int steps = std::max(1, static_cast<int>(length / sampleStep));
            for (int s = 0; s <= steps; ++s) {
                const double t = static_cast<double>(s) / steps;
                Covered_.Add(TGeoPoint{a.Lat + (b.Lat - a.Lat) * t, a.Lon + (b.Lon - a.Lon) * t});
            }
            // Graph-POI pass for this edge: precomputed attachments (T, dist) feed the same
            // running-min as the old per-POI scan would have, but with no grid query and no
            // ProjectOntoSegment at search time. arc = legCum[j] + T * length (length here is
            // legCum[j+1] - legCum[j]).
            const std::vector<TPoiAttach>& attach = Graph.EdgePoiAttach();
            for (uint32_t k = 0; k < attachCount; ++k) {
                const TPoiAttach& at = attach[attachStart + k];
                if (at.Dist <= Config.PoiVisitRadiusMeters) {
                    UpdatePoi(at.Gi, at.Dist, legCum[j] + at.T * length);
                }
            }
            Length_ += length;
        }
        legCum[legNodes.size() - 1] = Length_;
        RunningCum_ = Length_;

        // --- extras pass: user "places" are added per search, so they are NOT in the graph
        // attachments. There are few of them, so scan the leg directly (same maths). ---
        for (uint32_t e = 0; e < ExtraPlaces.size(); ++e) {
            const TGeoPoint& exLoc = ExtraPlaces[e].Location;
            double bestDist = std::numeric_limits<double>::infinity();
            double bestArc = 0.0;
            for (size_t j = 0; j + 1 < legNodes.size(); ++j) {
                const TSegmentProjection pr = ProjectOntoSegment(exLoc, loc[j], loc[j + 1], mPerLon[j]);
                if (pr.DistanceMeters < bestDist) {
                    bestDist = pr.DistanceMeters;
                    bestArc = legCum[j] + pr.T * (legCum[j + 1] - legCum[j]);
                }
            }
            if (bestDist <= Config.PoiVisitRadiusMeters) {
                UpdatePoi(static_cast<uint32_t>(GraphPoiCount + e), bestDist, bestArc);
            }
        }
    }

    void TIncrementalScorer::PopLeg() {
        const TCheckpoint cp = Checkpoints_.back();
        Checkpoints_.pop_back();
        Covered_.RollbackTo(cp.GridMark);
        PerMeter_ = cp.PerMeter;
        Length_ = cp.Length;
        Forest_ = cp.Forest;
        RunningCum_ = cp.RunningCum;
        while (PoiUndo_.size() > cp.PoiUndoMark) {
            const TPoiUndo u = PoiUndo_.back();
            PoiUndo_.pop_back();
            if (u.Existed) {
                Pois_[u.Index] = u.Old;
            } else {
                Pois_.erase(u.Index);
            }
        }
    }

    TScoredRoute TIncrementalScorer::ScoreClose(const std::vector<uint32_t>& fullPath,
                                                const std::vector<uint32_t>& closingNodes) {
        PushLeg(closingNodes);  // temporarily extend to the goal

        // Spacing-cap pass over the visited POIs (sorted by arc) — same as ScorePois.
        struct TVisit {
            const TPoi* Poi;
            double Arc;
        };
        std::vector<TVisit> visits;
        visits.reserve(Pois_.size());
        for (const auto& [gi, st] : Pois_) {
            visits.push_back({&PoiByGlobalIndex(gi), st.Arc});
        }
        std::sort(visits.begin(), visits.end(),
                  [](const TVisit& l, const TVisit& r) { return l.Arc < r.Arc; });

        TScoredRoute result;
        bool haveWater = false, haveBeach = false, haveChurch = false;
        double lastWaterArc = 0.0, lastBeachArc = 0.0, lastChurchArc = 0.0;
        for (const TVisit& v : visits) {
            const TPoi& poi = *v.Poi;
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
            const double bonus =
                poi.OverrideBonus.has_value() ? *poi.OverrideBonus : Config.PoiBonus(poi);
            result.PoiScore += bonus;
            result.VisitedPois.push_back(poi);
        }

        result.PerMeterScore = PerMeter_;
        result.LengthMeters = Length_;
        result.ForestMeters = Forest_;
        result.Score = result.PerMeterScore + result.PoiScore;
        result.Polyline.reserve(fullPath.size());
        for (uint32_t node : fullPath) {
            result.Polyline.push_back(Graph.NodeLocation(node));
        }

        PopLeg();  // undo the closing leg
        return result;
    }
} // namespace NMoses
