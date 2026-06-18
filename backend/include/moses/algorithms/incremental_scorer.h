#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "moses/algorithms/scorer.h"  // TScoredRoute
#include "moses/algorithms/scoring_config.h"
#include "moses/formats/poi.h"
#include "moses/graph/graph.h"
#include "moses/util/geo.h"

namespace NMoses {
    // Incremental route scorer for the prefix DFS: push a leg as the prefix grows, pop on
    // backtrack, and score (prefix + a closing leg) without rebuilding from scratch. It
    // mirrors TRouteScorer's maths exactly so the result matches Score(fullPath) — the
    // per-meter re-walk grid is journalled for rollback, the POI closest-point/arc are
    // kept as a running minimum over legs, and the arc accumulates on one running sum so
    // floating-point grouping matches the from-scratch pass.
    class TIncrementalScorer {
    public:
        TIncrementalScorer(const TGraph& graph, const TScoringConfig& config,
                           std::vector<TPoi> extraPlaces);

        void Reset();  // start a fresh route (empty prefix)

        // Append a leg whose first node is the prefix's current last node; its segments
        // [legNodes[i], legNodes[i+1]] extend the route.
        void PushLeg(const std::vector<uint32_t>& legNodes);
        void PopLeg();  // undo the last PushLeg

        // Score the route = current prefix + `closingNodes` (closingNodes[0] == prefix's
        // last node). Does not commit the closing leg. `fullPath` is the whole node path,
        // used only to fill the result polyline.
        TScoredRoute ScoreClose(const std::vector<uint32_t>& fullPath,
                                const std::vector<uint32_t>& closingNodes);

    private:
        // A coverage grid that records every Add so a leg's points can be rolled back.
        struct TGrid {
            double CellDeg = 0.0005;
            std::unordered_map<int64_t, std::vector<TGeoPoint>> Cells;
            std::vector<int64_t> Journal;  // cell keys in add order
            size_t Points = 0;

            int32_t Cell(double v) const;
            int64_t Key(const TGeoPoint& p) const;
            bool Empty() const { return Points == 0; }
            size_t Mark() const { return Journal.size(); }
            void Add(const TGeoPoint& p);
            void RollbackTo(size_t mark);
            bool AnyWithin(const TGeoPoint& p, double meters) const;
        };

        // One running POI candidate: closest distance to the route so far and its arc.
        struct TPoiState {
            double Dist;
            double Arc;
        };
        // Saved POI-map entry for rollback.
        struct TPoiUndo {
            uint32_t Index;
            bool Existed;
            TPoiState Old;
        };
        struct TCheckpoint {
            size_t GridMark;
            double PerMeter, Length, Forest, RunningCum;
            size_t PoiUndoMark;
        };

        const TPoi& PoiByGlobalIndex(uint32_t globalIndex) const;
        std::vector<uint32_t> NearbyPoiIndices(const std::vector<TGeoPoint>& polyline) const;
        void UpdatePoi(uint32_t globalIndex, double dist, double arc);

        const TGraph& Graph;
        const TScoringConfig& Config;
        std::vector<TPoi> ExtraPlaces;

        // POI spatial index (same scheme as TRouteScorer).
        double PoiCellDeg = 0.0;
        std::unordered_map<int64_t, std::vector<uint32_t>> PoiCells;
        size_t GraphPoiCount = 0;

        // Mutable route state.
        TGrid Covered_;
        double PerMeter_ = 0.0, Length_ = 0.0, Forest_ = 0.0, RunningCum_ = 0.0;
        std::unordered_map<uint32_t, TPoiState> Pois_;
        std::vector<TPoiUndo> PoiUndo_;
        std::vector<TCheckpoint> Checkpoints_;
    };
} // namespace NMoses
