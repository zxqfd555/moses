#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "moses/formats/poi.h"
#include "moses/formats/way.h"
#include "moses/util/geo.h"

namespace NMoses {
    // A scored POI "pulled in" by an edge: its global index plus the projection of the POI
    // onto this directed segment (clamped parameter T in [0,1] and perpendicular distance).
    // Precomputed at graph build so scoring is a per-edge lookup instead of a per-POI scan
    // over the whole polyline. Indexed for one DIRECTED edge (the projection's T/Dist depend
    // on traversal direction via MetersPerLon(a.Lat)).
    struct TPoiAttach {
        uint32_t Gi = 0;
        double T = 0.0;
        double Dist = 0.0;
    };

    // A directed, walkable connection to another node. The graph stores both
    // directions of every OSM segment so walks can go either way.
    struct TGraphEdge {
        uint32_t To = 0;
        float LengthMeters = 0.0f;
        EWayKind Kind = EWayKind::Unknown;
        TWayAttributes Attrs;
        // Scored graph POIs within the visit radius of this segment: a [start, start+count)
        // slice of TGraph::EdgePoiAttach(). 0/0 when none (the common case).
        uint32_t PoiAttachStart = 0;
        uint32_t PoiAttachCount = 0;
    };

    // An immutable routing graph: nodes (coordinates), CSR adjacency, points of
    // interest, and a coarse spatial grid for nearest-node lookups. Built by
    // TGraphBuilder; consumed by the pathfinder and the solvers.
    class TGraph {
    public:
        size_t NodeCount() const { return Locations.size(); }
        size_t EdgeCount() const { return Edges.size(); }

        const TGeoPoint& NodeLocation(uint32_t node) const { return Locations[node]; }

        // Outgoing edges of a node (a contiguous slice of the CSR array).
        std::span<const TGraphEdge> EdgesOf(uint32_t node) const {
            return std::span<const TGraphEdge>(Edges.data() + EdgeOffsets[node],
                                               EdgeOffsets[node + 1] - EdgeOffsets[node]);
        }

        const std::vector<TPoi>& Pois() const { return PoiList; }

        // Flat pool of per-edge POI attachments (see TGraphEdge::PoiAttachStart/Count).
        const std::vector<TPoiAttach>& EdgePoiAttach() const { return PoiAttach; }

        // Convenience amenities along the way (all drinking water, toilets, picnic
        // tables). These are NOT scored — they only annotate finished routes so the
        // hiker knows where to refill, rest, or eat.
        const std::vector<TPoi>& Amenities() const { return AmenityList; }

        // The edge from `a` to `b`, if one exists (used by the scorer).
        std::optional<TGraphEdge> EdgeBetween(uint32_t a, uint32_t b) const;

        // Nearest node to a coordinate, within `maxMeters`. Empty if none.
        std::optional<uint32_t> NearestNode(const TGeoPoint& p, double maxMeters = 1e12) const;

        // Connected-component id of a node, and the size of a node's component.
        uint32_t ComponentOf(uint32_t node) const { return NodeComponent[node]; }
        size_t ComponentSizeOf(uint32_t node) const { return ComponentSizes[NodeComponent[node]]; }

        // Result of resolving a request's endpoints to routable graph nodes.
        struct TEndpointSnap {
            std::optional<uint32_t> StartNode;
            std::optional<uint32_t> GoalNode;  // equals StartNode for a loop
            bool StartFound = false;  // any node sits within radius of the start
            bool EndFound = false;    // any node within radius of the end (true for loops)
            bool Connected = false;   // StartNode and GoalNode exist and share a component
        };

        // Resolve start (and, for A->B, end) to nodes that are actually routable.
        // We avoid snapping onto isolated fragments: for A->B we pick the connected
        // component nearest to BOTH ends (so a path exists by construction); for a
        // loop we pick the largest component near the start. `Connected` is false
        // when no shared/usable component is reachable within `maxMeters`.
        TEndpointSnap SnapEndpoints(const TGeoPoint& start, const std::optional<TGeoPoint>& end,
                                    double maxMeters = 2000.0) const;

    private:
        friend class TGraphBuilder;

        std::vector<TGeoPoint> Locations;
        std::vector<uint32_t> EdgeOffsets;  // size NodeCount()+1 (CSR row pointers)
        std::vector<TGraphEdge> Edges;      // size EdgeCount()
        std::vector<TPoiAttach> PoiAttach;  // flat per-edge POI attachments (CSR via edges)
        std::vector<TPoi> PoiList;
        std::vector<TPoi> AmenityList;

        // Connected components (a path exists between two nodes iff same component).
        std::vector<uint32_t> NodeComponent;  // size NodeCount(); component id per node
        std::vector<uint32_t> ComponentSizes;  // node count per component

        // Nearest node to `p` within `maxMeters`, per connected component it belongs
        // to: component id -> {nearest node, distance}. Used by SnapEndpoints.
        struct TCompNearest {
            uint32_t Node = 0;
            double Dist = 0.0;
        };
        std::unordered_map<uint32_t, TCompNearest> NearestNodePerComponent(const TGeoPoint& p,
                                                                           double maxMeters) const;

        // Spatial grid: cell key -> node ids in that cell. Cell size is fixed and
        // small (~200 m) so nearest-node lookups touch only a few cells.
        double GridCellDeg = 0.0;
        std::unordered_map<int64_t, std::vector<uint32_t>> Grid;
        // Occupied-cell extent, so the nearest-node ring search has a finite,
        // data-derived bound (never an overflowing one).
        int32_t GridMinX = 0, GridMaxX = 0, GridMinY = 0, GridMaxY = 0;

        int64_t CellKey(int32_t cx, int32_t cy) const {
            return (static_cast<int64_t>(cx) << 32) ^ static_cast<uint32_t>(cy);
        }
    };

    // Accumulates nodes/edges/POIs from one or more parsed OSM tiles, then bakes an
    // immutable TGraph. Vertices are merged by quantised coordinate, so segments of
    // different ways that share an OSM node (identical coordinates) connect.
    class TGraphBuilder {
    public:
        // Get-or-create the dense index for a coordinate.
        uint32_t AddNode(const TGeoPoint& location);

        // Add a walkable connection (both directions) between two existing nodes.
        void AddEdge(uint32_t a, uint32_t b, EWayKind kind, const TWayAttributes& attrs);

        void AddPoi(const TPoi& poi);
        void AddAmenity(const TPoi& amenity);

        size_t NodeCount() const { return Locations.size(); }

        // `pruneDeadEnds` strips no-POI dead-end tails (see PruneNoPoiDeadEnds). Off by
        // default so small test fixtures (often POI-less trees) are left intact; the
        // production graph build turns it on. `poiAttachRadiusMeters` MUST equal the
        // scorer's PoiVisitRadiusMeters so the precomputed attachments match what the
        // scorer would have found by scanning (bit-identical).
        TGraph Build(double gridCellDeg = 0.002, bool pruneDeadEnds = false,
                     double poiAttachRadiusMeters = 60.0) const;

    private:
        std::vector<TGeoPoint> Locations;
        // Quantised-coordinate key -> dense node index, for vertex merging.
        std::unordered_map<int64_t, uint32_t> CoordToNode;
        // Collected directed edges, grouped into CSR at Build() time.
        std::vector<std::pair<uint32_t, TGraphEdge>> PendingEdges;
        std::vector<TPoi> PoiList;
        std::vector<TPoi> AmenityList;

        static int64_t QuantiseKey(const TGeoPoint& p);
    };
} // namespace NMoses
