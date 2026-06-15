#pragma once

// JSON (de)serialisation for the proxy types. We define to_json/from_json in the
// NMoses namespace so nlohmann::json finds them by ADL. TGeoPoint serialises to a
// compact [lat, lon] array (Leaflet-friendly and small for long polylines).

#include <nlohmann/json.hpp>

#include "moses/formats/poi.h"
#include "moses/formats/route.h"
#include "moses/formats/route_request.h"
#include "moses/util/geo.h"

namespace NMoses {
    inline void to_json(nlohmann::json& j, const TGeoPoint& p) {
        j = nlohmann::json::array({p.Lat, p.Lon});
    }
    inline void from_json(const nlohmann::json& j, TGeoPoint& p) {
        p.Lat = j.at(0).get<double>();
        p.Lon = j.at(1).get<double>();
    }

    inline void to_json(nlohmann::json& j, const TPoi& poi) {
        j = nlohmann::json{
            {"location", poi.Location},
            {"kind", PoiKindName(poi.Kind)},
            {"name", poi.Name},
        };
        if (!poi.Subtype.empty()) {
            j["subtype"] = poi.Subtype;
        }
        if (!poi.Link.empty()) {
            j["link"] = poi.Link;
        }
        if (!poi.WikipediaUrl.empty()) {
            j["wikipediaUrl"] = poi.WikipediaUrl;
        }
        if (poi.OnWikipedia) {
            j["onWikipedia"] = true;
        }
        if (poi.OverrideBonus.has_value()) {
            j["bonus"] = *poi.OverrideBonus;
        }
    }

    inline void from_json(const nlohmann::json& j, TPoi& poi) {
        poi.Location = j.at("location").get<TGeoPoint>();
        poi.Kind = PoiKindFromName(j.value("kind", "other"));
        poi.Name = j.value("name", "");
        poi.Subtype = j.value("subtype", "");
        poi.Link = j.value("link", "");
        poi.WikipediaUrl = j.value("wikipediaUrl", "");
        poi.OnWikipedia = j.value("onWikipedia", false);
        if (j.contains("bonus") && !j.at("bonus").is_null()) {
            poi.OverrideBonus = j.at("bonus").get<double>();
        }
    }

    inline void to_json(nlohmann::json& j, const TRoute& route) {
        j = nlohmann::json{
            {"polyline", route.Polyline},
            {"lengthMeters", route.LengthMeters},
            {"forestMeters", route.ForestMeters},
            {"elevationGainMeters", route.ElevationGainMeters},
            {"elevationLossMeters", route.ElevationLossMeters},
            {"score", route.Score},
            {"pois", route.VisitedPois},
            {"amenities", route.Amenities},
        };
    }

    inline void from_json(const nlohmann::json& j, TRoute& route) {
        route.Polyline = j.at("polyline").get<std::vector<TGeoPoint>>();
        route.LengthMeters = j.value("lengthMeters", 0.0);
        route.ForestMeters = j.value("forestMeters", 0.0);
        route.ElevationGainMeters = j.value("elevationGainMeters", 0.0);
        route.ElevationLossMeters = j.value("elevationLossMeters", 0.0);
        route.Score = j.value("score", 0.0);
        if (j.contains("pois")) {
            route.VisitedPois = j.at("pois").get<std::vector<TPoi>>();
        }
        if (j.contains("amenities")) {
            route.Amenities = j.at("amenities").get<std::vector<TPoi>>();
        }
    }

    // Parse an incoming search request. Missing optional fields fall back to the
    // documented defaults; an absent/null "end" means a loop.
    inline void from_json(const nlohmann::json& j, TRouteRequest& req) {
        req.Start = j.at("start").get<TGeoPoint>();
        if (j.contains("end") && !j.at("end").is_null()) {
            req.End = j.at("end").get<TGeoPoint>();
        }
        req.MinLengthMeters = j.value("minLengthMeters", DEFAULT_MIN_LENGTH_M);
        req.MaxLengthMeters = j.value("maxLengthMeters", DEFAULT_MAX_LENGTH_M);
        req.MaxRoutes = j.value("maxRoutes", DEFAULT_MAX_ROUTES);
        req.Solver = j.value("solver", std::string("branch_and_bound"));
        req.MaxSolveSeconds = j.value("maxSolveSeconds", DEFAULT_MAX_SOLVE_SECONDS);
    }
} // namespace NMoses
