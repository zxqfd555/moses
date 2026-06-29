#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "moses/formats/poi.h"
#include "moses/formats/way.h"
#include "moses/graph/graph.h"
#include "moses/graph/poi_factory.h"
#include "moses/util/geo.h"

namespace NMoses {
    // Classify a highway tag value into our coarse walking-surface kinds.
    // Returns Unknown for unrecognised values (the caller may still keep them).
    EWayKind ClassifyHighway(const std::string& highwayValue);

    // The result of classifying a POI: our coarse kind plus the specific OSM value
    // that triggered it (e.g. kind=Other, subtype="monument").
    struct TPoiClassification {
        EPoiKind Kind = EPoiKind::Other;
        std::string Subtype;
    };

    // Decide whether an OSM node's tags make it a point of interest, and of which
    // kind/subtype. Empty if the node is not interesting.
    std::optional<TPoiClassification> ClassifyPoiNode(const nlohmann::json& tags);

    // Build a "learn more" URL from website/wikipedia/wikidata tags. Empty if none.
    std::string DerivePoiLink(const nlohmann::json& tags);

    // Decide whether an OSM node is a convenience amenity worth flagging on a route
    // (drinking water, toilets, picnic table). Returns the normalised subtype
    // ("water", "toilets", "picnic_table"); empty if it is none of these. Amenities
    // are display-only and never scored.
    std::optional<std::string> ClassifyAmenityNode(const nlohmann::json& tags);

    // Accumulates parsed OSM elements from one or more Overpass tiles, then bakes a
    // routing graph. Edge attributes (AlongWater / InPark) are derived in a second
    // pass from water lines and park/forest polygons seen across all tiles.
    class TOsmParser {
    public:
        // Feed one Overpass `out geom` JSON document (one tile). May be called many
        // times before Build(). Parses + classifies the raw OSM elements.
        void AddOverpassJson(const nlohmann::json& root);

        // Pre-classified binary tile format (the pack uses this instead of JSON to skip
        // both JSON parsing AND tag re-classification at search time — the dominant cost
        // on dense areas). SerializeState writes the classified elements accumulated so
        // far as a flat little-endian blob; AddBinaryTile appends the elements from such
        // a blob produced by SerializeState (the prep classifies once and stores it; a
        // search just deserializes typed records — no DOM, no tag compares). A malformed
        // or empty blob adds nothing. Little-endian; tiles are a local cache.
        std::string SerializeState() const;
        void AddBinaryTile(std::string_view blob);

        // Bake the accumulated data into an immutable graph.
        //
        // Castles/manors are kept only if they look visitable. Within
        // `castleAccessRadiusM` the builder measures their surroundings (distinct
        // point categories, total points, whether there are toilets) and keeps a
        // castle if it documents visitor access (opening hours / fee) OR has at least
        // `castleMinCategories` categories OR `castleMinCategoriesWithToilets`
        // categories plus toilets OR `castleMinPoints` points. It also stamps the
        // category/point counts onto each kept castle for the diversity bonus. Every
        // other POI kind is kept unconditionally.
        TGraph Build(double castleAccessRadiusM = 350.0, int castleMinCategories = 5,
                     int castleMinCategoriesWithToilets = 3, int castleMinPoints = 15) const;

        // Exposed for testing / introspection.
        size_t HighwayCount() const { return Highways.size(); }
        size_t WaterVertexCount() const { return WaterVertices.size(); }
        size_t ParkRingCount() const { return ParkRings.size(); }
        size_t PoiCount() const { return Pois.size(); }
        size_t AmenityCount() const { return Amenities.size(); }

        // Strip no-POI dead-end tails when baking the graph (production turns this on;
        // off by default so unit-test fixtures are untouched).
        bool PruneDeadEnds = false;

    private:
        struct THighway {
            EWayKind Kind = EWayKind::Unknown;
            std::vector<TGeoPoint> Geometry;
        };
        struct TPolygon {
            std::vector<TGeoPoint> Ring;
            TBoundingBox Bounds;   // cached for quick rejection in point-in-polygon
            bool IsForest = false; // forest/wood (vs. a plain park) — for the stat
        };

        std::vector<THighway> Highways;
        std::vector<TGeoPoint> WaterVertices;
        std::vector<TPolygon> ParkRings;
        std::vector<std::unique_ptr<IPoi>> Pois;
        std::vector<TPoi> Amenities;
    };
} // namespace NMoses
