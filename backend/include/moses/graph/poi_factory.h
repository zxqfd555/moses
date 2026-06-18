#pragma once

#include <memory>
#include <string_view>

#include <nlohmann/json.hpp>

#include "moses/formats/poi.h"
#include "moses/util/geo.h"

namespace NMoses {
    // A parsed point of interest, as a polymorphic object so a kind can carry its own
    // traits. Almost every kind uses the default implementation; only castles/manors
    // expose visitor access (opening hours / entry fee), which the graph builder
    // combines with their surroundings to decide whether to keep them. Instances are
    // made by the factory below.
    class IPoi {
    public:
        virtual ~IPoi() = default;

        // The assembled POI data (location, kind, name, links).
        virtual const TPoi& Data() const = 0;

        // True iff the place documents that visitors are welcome (opening hours or an
        // entry fee). Only castles/manors set this; everything else returns false and
        // is kept unconditionally.
        virtual bool HasVisitorAccess() const { return false; }
    };

    // Build the POI object for an OSM element's tags at `loc`, or nullptr if the tags
    // do not describe a point of interest we score. Used for both node POIs and area
    // POIs (passed their centroid).
    std::unique_ptr<IPoi> CreatePoi(const TGeoPoint& loc, const nlohmann::json& tags);

    // The coarse "category" of a POI or amenity, used to measure how varied a castle's
    // surroundings are (e.g. "castle", "church", "viewpoint", "memorial", "water",
    // "toilets"). Distinct categories near a castle signal a real, visitable place.
    std::string_view PoiCategory(const TPoi& poi);
} // namespace NMoses
