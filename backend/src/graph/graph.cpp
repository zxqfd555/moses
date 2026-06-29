#include "moses/graph/graph.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <queue>
#include <unordered_set>
#include <utility>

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

    std::unordered_map<uint32_t, TGraph::TCompNearest> TGraph::NearestNodePerComponent(
        const TGeoPoint& p, double maxMeters) const {
        std::unordered_map<uint32_t, TCompNearest> best;
        if (Locations.empty() || GridCellDeg <= 0.0) {
            return best;
        }
        const int32_t cx = static_cast<int32_t>(std::floor(p.Lon / GridCellDeg));
        const int32_t cy = static_cast<int32_t>(std::floor(p.Lat / GridCellDeg));
        const double metersPerRing = GridCellDeg * (M_PI / 180.0) * 6371000.0;

        // Scan every cell whose nearest edge is within maxMeters of the query.
        int32_t maxRing = static_cast<int32_t>(maxMeters / metersPerRing + 2.0);
        const int32_t extent = std::max(std::max(std::abs(cx - GridMinX), std::abs(cx - GridMaxX)),
                                        std::max(std::abs(cy - GridMinY), std::abs(cy - GridMaxY))) + 1;
        maxRing = std::min(maxRing, extent);

        for (int32_t dy = -maxRing; dy <= maxRing; ++dy) {
            for (int32_t dx = -maxRing; dx <= maxRing; ++dx) {
                auto it = Grid.find(CellKey(cx + dx, cy + dy));
                if (it == Grid.end()) {
                    continue;
                }
                for (uint32_t node : it->second) {
                    const double d = HaversineMeters(p, Locations[node]);
                    if (d > maxMeters) {
                        continue;
                    }
                    const uint32_t comp = NodeComponent[node];
                    auto found = best.find(comp);
                    if (found == best.end() || d < found->second.Dist) {
                        best[comp] = TCompNearest{node, d};
                    }
                }
            }
        }
        return best;
    }

    TGraph::TEndpointSnap TGraph::SnapEndpoints(const TGeoPoint& start,
                                                const std::optional<TGeoPoint>& end,
                                                double maxMeters) const {
        TEndpointSnap out;
        const auto startByComp = NearestNodePerComponent(start, maxMeters);
        out.StartFound = !startByComp.empty();

        if (!end.has_value()) {
            // Loop: anchor on the largest component near the start (skip fragments).
            const TCompNearest* pick = nullptr;
            size_t pickSize = 0;
            for (const auto& [comp, cand] : startByComp) {
                const size_t size = ComponentSizes[comp];
                if (!pick || size > pickSize || (size == pickSize && cand.Dist < pick->Dist)) {
                    pick = &cand;
                    pickSize = size;
                }
            }
            if (pick) {
                out.StartNode = pick->Node;
                out.GoalNode = pick->Node;
                out.EndFound = true;
                out.Connected = true;
            }
            return out;
        }

        // A->B: pick the component nearest to BOTH ends (so a path exists), choosing
        // the one that minimises the total snap displacement. This naturally skips an
        // isolated fragment near one end, since it won't be near the other.
        const auto endByComp = NearestNodePerComponent(*end, maxMeters);
        out.EndFound = !endByComp.empty();
        double bestTotal = std::numeric_limits<double>::infinity();
        for (const auto& [comp, sCand] : startByComp) {
            auto gIt = endByComp.find(comp);
            if (gIt == endByComp.end()) {
                continue;
            }
            const double total = sCand.Dist + gIt->second.Dist;
            if (total < bestTotal) {
                bestTotal = total;
                out.StartNode = sCand.Node;
                out.GoalNode = gIt->second.Node;
            }
        }
        out.Connected = out.StartNode.has_value();
        return out;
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

    // Iteratively strip dead-end tails that reach no scored POI. A degree-1 node with no
    // POI within `protectRadiusM` can never sit on a sensible route (a route into it must
    // turn back — a penalised out-and-back), so removing it, and cascading back to the
    // first real junction, shrinks the graph without touching any through-path or POI
    // access. Returns the surviving locations + edges (node ids compacted).
    static void PruneNoPoiDeadEnds(std::vector<TGeoPoint>& locations,
                                   std::vector<std::pair<uint32_t, TGraphEdge>>& edges,
                                   const std::vector<TPoi>& pois, double protectRadiusM) {
        const size_t n = locations.size();
        if (n == 0) {
            return;
        }
        // Undirected adjacency and degree (PendingEdges already holds both directions).
        std::vector<std::vector<uint32_t>> adj(n);
        for (const auto& [from, e] : edges) {
            adj[from].push_back(e.To);
        }

        // Protect nodes near a scored POI so its access stays reachable. POIs go into a
        // coarse grid (cell ~ radius) so each node is a few cell lookups.
        constexpr double kMperDeg = 6371000.0 * M_PI / 180.0;
        const double cellDeg = std::max(0.0001, protectRadiusM / kMperDeg);
        const auto cellKey = [&](const TGeoPoint& p) {
            const int32_t cx = static_cast<int32_t>(std::floor(p.Lon / cellDeg));
            const int32_t cy = static_cast<int32_t>(std::floor(p.Lat / cellDeg));
            return (static_cast<int64_t>(cx) << 32) ^ static_cast<uint32_t>(cy);
        };
        std::unordered_map<int64_t, std::vector<TGeoPoint>> poiGrid;
        for (const TPoi& poi : pois) {
            poiGrid[cellKey(poi.Location)].push_back(poi.Location);
        }
        const auto poiNear = [&](const TGeoPoint& p) {
            const int32_t cx = static_cast<int32_t>(std::floor(p.Lon / cellDeg));
            const int32_t cy = static_cast<int32_t>(std::floor(p.Lat / cellDeg));
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    auto it = poiGrid.find((static_cast<int64_t>(cx + dx) << 32) ^
                                           static_cast<uint32_t>(cy + dy));
                    if (it == poiGrid.end()) {
                        continue;
                    }
                    for (const TGeoPoint& q : it->second) {
                        if (HaversineMeters(p, q) <= protectRadiusM) {
                            return true;
                        }
                    }
                }
            }
            return false;
        };
        std::vector<char> prot(n, 0);
        for (uint32_t v = 0; v < n; ++v) {
            prot[v] = poiNear(locations[v]) ? 1 : 0;
        }

        // Leaf-strip: repeatedly remove unprotected degree<=1 nodes, cascading.
        std::vector<int> deg(n);
        for (uint32_t v = 0; v < n; ++v) {
            deg[v] = static_cast<int>(adj[v].size());
        }
        std::vector<char> removed(n, 0);
        std::queue<uint32_t> q;
        for (uint32_t v = 0; v < n; ++v) {
            if (!prot[v] && deg[v] <= 1) {
                q.push(v);
            }
        }
        while (!q.empty()) {
            const uint32_t v = q.front();
            q.pop();
            if (removed[v] || prot[v] || deg[v] > 1) {
                continue;
            }
            removed[v] = 1;
            for (uint32_t nb : adj[v]) {
                if (!removed[nb] && --deg[nb] <= 1 && !prot[nb]) {
                    q.push(nb);
                }
            }
        }

        // Compact surviving nodes and remap edges.
        std::vector<uint32_t> remap(n, 0xFFFFFFFFu);
        std::vector<TGeoPoint> keptLoc;
        keptLoc.reserve(n);
        for (uint32_t v = 0; v < n; ++v) {
            if (!removed[v]) {
                remap[v] = static_cast<uint32_t>(keptLoc.size());
                keptLoc.push_back(locations[v]);
            }
        }
        std::vector<std::pair<uint32_t, TGraphEdge>> keptEdges;
        keptEdges.reserve(edges.size());
        for (const auto& [from, e] : edges) {
            if (removed[from] || removed[e.To]) {
                continue;
            }
            TGraphEdge ne = e;
            ne.To = remap[e.To];
            keptEdges.emplace_back(remap[from], ne);
        }
        locations.swap(keptLoc);
        edges.swap(keptEdges);
    }

    TGraph TGraphBuilder::Build(double gridCellDeg, bool pruneDeadEnds,
                                double poiAttachRadiusMeters) const {
        TGraph g;
        g.PoiList = PoiList;
        g.AmenityList = AmenityList;
        g.GridCellDeg = gridCellDeg;

        // Optionally strip no-POI dead-end tails before baking the graph.
        std::vector<TGeoPoint> locations = Locations;
        std::vector<std::pair<uint32_t, TGraphEdge>> pendingEdges = PendingEdges;

        // Dedup exact-duplicate directed edges. Self-contained tiling stores a way in
        // every tile it crosses, so a boundary way loaded from two adjacent tiles yields
        // the same (from, to, kind, attrs) edge twice; keep the first occurrence. Parallel
        // edges from genuinely different ways (differing kind/attrs) are preserved. With
        // one-copy data (small fixtures) there are no duplicates, so this is a no-op.
        {
            const auto edgeKey = [](uint32_t from, const TGraphEdge& e) -> uint64_t {
                const uint64_t a = static_cast<uint64_t>(from) & 0xFFFFFFFull;  // 28 bits
                const uint64_t b = static_cast<uint64_t>(e.To) & 0xFFFFFFFull;  // 28 bits
                const uint64_t k = static_cast<uint64_t>(e.Kind) & 0x3ull;
                const uint64_t attr = (e.Attrs.AlongWater ? 1u : 0u) | (e.Attrs.InPark ? 2u : 0u) |
                                      (e.Attrs.InForest ? 4u : 0u);
                return (a << 36) | (b << 8) | (k << 3) | attr;
            };
            std::unordered_set<uint64_t> seen;
            seen.reserve(pendingEdges.size());
            std::vector<std::pair<uint32_t, TGraphEdge>> deduped;
            deduped.reserve(pendingEdges.size());
            for (const auto& pe : pendingEdges) {
                if (seen.insert(edgeKey(pe.first, pe.second)).second) {
                    deduped.push_back(pe);
                }
            }
            pendingEdges.swap(deduped);
        }

        if (pruneDeadEnds) {
            PruneNoPoiDeadEnds(locations, pendingEdges, PoiList, 80.0);
        }

        g.Locations = locations;
        const size_t nodeCount = locations.size();

        // Build CSR adjacency: count per node, prefix-sum offsets, scatter edges.
        g.EdgeOffsets.assign(nodeCount + 1, 0);
        for (const auto& [from, edge] : pendingEdges) {
            ++g.EdgeOffsets[from + 1];
        }
        for (size_t i = 0; i < nodeCount; ++i) {
            g.EdgeOffsets[i + 1] += g.EdgeOffsets[i];
        }
        g.Edges.resize(pendingEdges.size());
        std::vector<uint32_t> cursor(g.EdgeOffsets.begin(), g.EdgeOffsets.end() - 1);
        for (const auto& [from, edge] : pendingEdges) {
            g.Edges[cursor[from]++] = edge;
        }

        // Connected components via union-find over the (undirected) edges. A route
        // between two nodes exists iff they share a component, so endpoint snapping
        // can avoid isolated fragments.
        std::vector<uint32_t> parent(nodeCount);
        std::iota(parent.begin(), parent.end(), 0u);
        std::function<uint32_t(uint32_t)> find = [&](uint32_t x) {
            while (parent[x] != x) {
                parent[x] = parent[parent[x]];  // path halving
                x = parent[x];
            }
            return x;
        };
        for (const auto& [from, edge] : pendingEdges) {
            const uint32_t a = find(from);
            const uint32_t b = find(edge.To);
            if (a != b) {
                parent[a] = b;
            }
        }
        g.NodeComponent.assign(nodeCount, 0);
        std::unordered_map<uint32_t, uint32_t> rootToComp;
        for (uint32_t node = 0; node < nodeCount; ++node) {
            const uint32_t root = find(node);
            auto [it, inserted] = rootToComp.try_emplace(root, static_cast<uint32_t>(g.ComponentSizes.size()));
            if (inserted) {
                g.ComponentSizes.push_back(0);
            }
            g.NodeComponent[node] = it->second;
            ++g.ComponentSizes[it->second];
        }

        // Build the spatial grid and track the occupied-cell extent.
        bool first = true;
        for (uint32_t node = 0; node < nodeCount; ++node) {
            const TGeoPoint& p = locations[node];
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

        // --- Per-edge POI attachments (graph POIs only) ---
        // For each DIRECTED edge, find scored POIs whose projection onto its segment is
        // within the visit radius and store (T, dist), computed with the SAME
        // ProjectOntoSegment the scorer uses. Edge-centric with a POI grid: each edge
        // only scans POIs in the grid cells its segment's bbox (+radius) spans — so one
        // unusually long segment no longer inflates the search for every POI (the old
        // POI-centric scan used a global maxEdgeLen reach, which was O(POIs x huge block)
        // and dominated graph build). Records are sorted by (edge, gi) before scatter so
        // each edge's attachments stay in gi order — bit-identical to the old scan.
        if (poiAttachRadiusMeters > 0.0 && !g.PoiList.empty() && !g.Edges.empty()) {
            std::unordered_map<int64_t, std::vector<uint32_t>> poiCells;
            for (uint32_t gi = 0; gi < g.PoiList.size(); ++gi) {
                const TGeoPoint& p = g.PoiList[gi].Location;
                const int32_t cx = static_cast<int32_t>(std::floor(p.Lon / gridCellDeg));
                const int32_t cy = static_cast<int32_t>(std::floor(p.Lat / gridCellDeg));
                poiCells[g.CellKey(cx, cy)].push_back(gi);
            }
            const double radLat = poiAttachRadiusMeters / METERS_PER_DEG_LAT;

            std::vector<std::pair<uint32_t, TPoiAttach>> records;
            for (uint32_t from = 0; from < nodeCount; ++from) {
                const TGeoPoint& a = g.Locations[from];
                const double mPerLon = MetersPerLon(a.Lat);
                const double radLon = poiAttachRadiusMeters / std::max(1.0, mPerLon);
                for (uint32_t ei = g.EdgeOffsets[from]; ei < g.EdgeOffsets[from + 1]; ++ei) {
                    const TGeoPoint& b = g.Locations[g.Edges[ei].To];
                    const int32_t cx0 =
                        static_cast<int32_t>(std::floor((std::min(a.Lon, b.Lon) - radLon) / gridCellDeg));
                    const int32_t cx1 =
                        static_cast<int32_t>(std::floor((std::max(a.Lon, b.Lon) + radLon) / gridCellDeg));
                    const int32_t cy0 =
                        static_cast<int32_t>(std::floor((std::min(a.Lat, b.Lat) - radLat) / gridCellDeg));
                    const int32_t cy1 =
                        static_cast<int32_t>(std::floor((std::max(a.Lat, b.Lat) + radLat) / gridCellDeg));
                    for (int32_t cx = cx0; cx <= cx1; ++cx) {
                        for (int32_t cy = cy0; cy <= cy1; ++cy) {
                            auto it = poiCells.find(g.CellKey(cx, cy));
                            if (it == poiCells.end()) {
                                continue;
                            }
                            for (uint32_t gi : it->second) {
                                const TSegmentProjection pr =
                                    ProjectOntoSegment(g.PoiList[gi].Location, a, b, mPerLon);
                                if (pr.DistanceMeters <= poiAttachRadiusMeters) {
                                    records.push_back({ei, {gi, pr.T, pr.DistanceMeters}});
                                }
                            }
                        }
                    }
                }
            }
            // Same per-edge order the old POI-centric scan produced (gi ascending).
            std::sort(records.begin(), records.end(), [](const auto& x, const auto& y) {
                return x.first != y.first ? x.first < y.first : x.second.Gi < y.second.Gi;
            });
            // CSR: count per edge, prefix-sum offsets, scatter (preserves gi order per edge).
            for (const auto& [ei, at] : records) {
                ++g.Edges[ei].PoiAttachCount;
            }
            uint32_t run = 0;
            for (TGraphEdge& e : g.Edges) {
                e.PoiAttachStart = run;
                run += e.PoiAttachCount;
            }
            g.PoiAttach.resize(records.size());
            std::vector<uint32_t> cursor(g.Edges.size());
            for (uint32_t ei = 0; ei < g.Edges.size(); ++ei) {
                cursor[ei] = g.Edges[ei].PoiAttachStart;
            }
            for (const auto& [ei, at] : records) {
                g.PoiAttach[cursor[ei]++] = at;
            }
        }

        return g;
    }
} // namespace NMoses
