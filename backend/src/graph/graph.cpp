#include "moses/graph/graph.h"

#include <algorithm>
#include <cmath>

namespace NMoses {
    // --- TGraph ----------------------------------------------------------------

    std::optional<TGraphEdge> TGraph::EdgeBetween(uint32_t a, uint32_t b) const {
        for (const TGraphEdge& e : EdgesOf(a)) {
            if (e.To == b) {
                return e;
            }
        }
        return std::nullopt;
    }

    std::optional<uint32_t> TGraph::NearestNode(const TGeoPoint& p, double maxMeters) const {
        if (Locations.empty() || GridCellDeg <= 0.0) {
            return std::nullopt;
        }

        const int32_t cx = static_cast<int32_t>(std::floor(p.Lon / GridCellDeg));
        const int32_t cy = static_cast<int32_t>(std::floor(p.Lat / GridCellDeg));

        std::optional<uint32_t> best;
        double bestDist = maxMeters;

        // Expand search rings of cells outward from the query cell. One ring step
        // covers GridCellDeg degrees, i.e. `metersPerRing` meters.
        const double metersPerRing = GridCellDeg * (M_PI / 180.0) * 6371000.0;

        // Bound the search by how far the occupied grid actually extends from the
        // query cell (plus one), and never search past maxMeters. Deriving the cap
        // from data avoids the int overflow a huge maxMeters would otherwise cause.
        int32_t maxRing = std::max(std::max(std::abs(cx - GridMinX), std::abs(cx - GridMaxX)),
                                   std::max(std::abs(cy - GridMinY), std::abs(cy - GridMaxY))) + 1;
        const double ringsForMax = maxMeters / metersPerRing + 2.0;
        if (ringsForMax < static_cast<double>(maxRing)) {
            maxRing = static_cast<int32_t>(ringsForMax);
        }

        for (int32_t ring = 0; ring <= maxRing; ++ring) {
            // Once we have a candidate, the nearest a still-unexplored ring could
            // hold is (ring-1)*metersPerRing away. Stop when that cannot beat best.
            if (best.has_value() && (ring - 1) * metersPerRing > bestDist) {
                break;
            }

            for (int32_t dy = -ring; dy <= ring; ++dy) {
                for (int32_t dx = -ring; dx <= ring; ++dx) {
                    // Only the outer shell of the (2*ring+1) square is new each step.
                    if (std::max(std::abs(dx), std::abs(dy)) != ring) {
                        continue;
                    }
                    auto it = Grid.find(CellKey(cx + dx, cy + dy));
                    if (it == Grid.end()) {
                        continue;
                    }
                    for (uint32_t node : it->second) {
                        const double d = HaversineMeters(p, Locations[node]);
                        if (d < bestDist) {
                            bestDist = d;
                            best = node;
                        }
                    }
                }
            }
        }
        return best;
    }

    // --- TGraphBuilder ---------------------------------------------------------

    int64_t TGraphBuilder::QuantiseKey(const TGeoPoint& p) {
        // ~1e-7 deg (~1 cm) quantisation: merges genuinely shared OSM vertices
        // without accidentally fusing distinct nearby ones.
        const int64_t lat = static_cast<int64_t>(std::llround(p.Lat * 1e7));
        const int64_t lon = static_cast<int64_t>(std::llround(p.Lon * 1e7));
        return (lat * 73856093) ^ (lon * 19349663);
    }

    uint32_t TGraphBuilder::AddNode(const TGeoPoint& location) {
        const int64_t key = QuantiseKey(location);
        auto it = CoordToNode.find(key);
        if (it != CoordToNode.end()) {
            return it->second;
        }
        const uint32_t index = static_cast<uint32_t>(Locations.size());
        Locations.push_back(location);
        CoordToNode.emplace(key, index);
        return index;
    }

    void TGraphBuilder::AddEdge(uint32_t a, uint32_t b, EWayKind kind, const TWayAttributes& attrs) {
        if (a == b) {
            return;  // skip self-loops from degenerate geometry
        }
        const float length = static_cast<float>(HaversineMeters(Locations[a], Locations[b]));
        PendingEdges.emplace_back(a, TGraphEdge{b, length, kind, attrs});
        PendingEdges.emplace_back(b, TGraphEdge{a, length, kind, attrs});
    }

    void TGraphBuilder::AddPoi(const TPoi& poi) {
        PoiList.push_back(poi);
    }

    void TGraphBuilder::AddAmenity(const TPoi& amenity) {
        AmenityList.push_back(amenity);
    }

    TGraph TGraphBuilder::Build(double gridCellDeg) const {
        TGraph g;
        g.Locations = Locations;
        g.PoiList = PoiList;
        g.AmenityList = AmenityList;
        g.GridCellDeg = gridCellDeg;

        const size_t nodeCount = Locations.size();

        // Build CSR adjacency: count per node, prefix-sum offsets, scatter edges.
        g.EdgeOffsets.assign(nodeCount + 1, 0);
        for (const auto& [from, edge] : PendingEdges) {
            ++g.EdgeOffsets[from + 1];
        }
        for (size_t i = 0; i < nodeCount; ++i) {
            g.EdgeOffsets[i + 1] += g.EdgeOffsets[i];
        }
        g.Edges.resize(PendingEdges.size());
        std::vector<uint32_t> cursor(g.EdgeOffsets.begin(), g.EdgeOffsets.end() - 1);
        for (const auto& [from, edge] : PendingEdges) {
            g.Edges[cursor[from]++] = edge;
        }

        // Build the spatial grid and track the occupied-cell extent.
        bool first = true;
        for (uint32_t node = 0; node < nodeCount; ++node) {
            const TGeoPoint& p = Locations[node];
            const int32_t cx = static_cast<int32_t>(std::floor(p.Lon / gridCellDeg));
            const int32_t cy = static_cast<int32_t>(std::floor(p.Lat / gridCellDeg));
            g.Grid[g.CellKey(cx, cy)].push_back(node);
            if (first) {
                g.GridMinX = g.GridMaxX = cx;
                g.GridMinY = g.GridMaxY = cy;
                first = false;
            } else {
                g.GridMinX = std::min(g.GridMinX, cx);
                g.GridMaxX = std::max(g.GridMaxX, cx);
                g.GridMinY = std::min(g.GridMinY, cy);
                g.GridMaxY = std::max(g.GridMaxY, cy);
            }
        }

        return g;
    }
} // namespace NMoses
