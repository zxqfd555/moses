#pragma once

#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "moses/util/geo.h"

namespace NMoses {
    // A coarse spatial hash of points supporting "is any stored point within R
    // meters of this query?". Used for the "along water" test and for re-walk
    // detection (have we already walked near here?).
    class TProximityGrid {
    public:
        explicit TProximityGrid(double cellDeg = 0.0005) : CellDeg(cellDeg) {}

        void Add(const TGeoPoint& p) {
            Cells[Key(p)].push_back(p);
        }

        bool AnyWithin(const TGeoPoint& p, double meters) const {
            const int32_t cx = Cell(p.Lon);
            const int32_t cy = Cell(p.Lat);
            // The query radius may exceed one cell, so widen the scan accordingly.
            const int32_t reach =
                static_cast<int32_t>(meters / (CellDeg * (M_PI / 180.0) * 6371000.0)) + 1;
            for (int32_t dy = -reach; dy <= reach; ++dy) {
                for (int32_t dx = -reach; dx <= reach; ++dx) {
                    auto it = Cells.find(PackKey(cx + dx, cy + dy));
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

        // How many stored points lie within `meters` of p. Like AnyWithin, but counts
        // every match instead of stopping at the first (used to judge how "built-up"
        // a spot is — e.g. the legacy castle-accessibility heuristic).
        int CountWithin(const TGeoPoint& p, double meters) const {
            const int32_t cx = Cell(p.Lon);
            const int32_t cy = Cell(p.Lat);
            const int32_t reach =
                static_cast<int32_t>(meters / (CellDeg * (M_PI / 180.0) * 6371000.0)) + 1;
            int count = 0;
            for (int32_t dy = -reach; dy <= reach; ++dy) {
                for (int32_t dx = -reach; dx <= reach; ++dx) {
                    auto it = Cells.find(PackKey(cx + dx, cy + dy));
                    if (it == Cells.end()) {
                        continue;
                    }
                    for (const TGeoPoint& q : it->second) {
                        if (HaversineMeters(p, q) <= meters) {
                            ++count;
                        }
                    }
                }
            }
            return count;
        }

        bool Empty() const { return Cells.empty(); }

    private:
        double CellDeg;
        std::unordered_map<int64_t, std::vector<TGeoPoint>> Cells;

        int32_t Cell(double v) const { return static_cast<int32_t>(std::floor(v / CellDeg)); }
        int64_t PackKey(int32_t cx, int32_t cy) const {
            return (static_cast<int64_t>(cx) << 32) ^ static_cast<uint32_t>(cy);
        }
        int64_t Key(const TGeoPoint& p) const { return PackKey(Cell(p.Lon), Cell(p.Lat)); }
    };
} // namespace NMoses
