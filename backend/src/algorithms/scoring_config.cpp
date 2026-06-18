#include "moses/algorithms/scoring_config.h"

#include <fstream>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace NMoses {
    double TScoringConfig::PerMeterScore(EWayKind kind, const TWayAttributes& attrs) const {
        double score = 0.0;
        switch (kind) {
            case EWayKind::MajorHighway:
                score = MajorHighwayPerMeter;
                break;
            case EWayKind::Path:
                score = PathPerMeter;
                break;
            case EWayKind::MinorRoad:
            case EWayKind::Unknown:  // unclassified ways are treated as minor roads
                score = MinorRoadPerMeter;
                break;
        }
        if (attrs.AlongWater) {
            score += AlongWaterPerMeter;
        }
        // Park and forest are mutually exclusive (set so in TOsmParser::Build), so at
        // most one of these fires — a forest path is worth the same as a park path.
        if (attrs.InForest) {
            score += ForestPerMeter;
        } else if (attrs.InPark) {
            score += ParkPerMeter;
        }
        return score;
    }

    double TScoringConfig::PoiBonus(EPoiKind kind) const {
        switch (kind) {
            case EPoiKind::Belvedere:         return BelvedereBonus;
            case EPoiKind::Castle:            return CastleBonus;
            case EPoiKind::TouristAttraction: return TouristAttractionBonus;
            case EPoiKind::DrinkingWater:     return DrinkingWaterBonus;
            case EPoiKind::Beach:             return BeachBonus;
            case EPoiKind::Church:            return ChurchBonus;
            case EPoiKind::Other:             return OtherBonus;
        }
        return OtherBonus;
    }

    double TScoringConfig::PoiBonus(const TPoi& poi) const {
        // The Wikipedia treatment only applies to eligible kinds: a fountain with a
        // `wikipedia` tag is still just a fountain (no bonus, no link).
        const bool wiki = poi.OnWikipedia && IsWikipediaEligible(poi.Kind);

        double bonus;
        if (poi.Kind == EPoiKind::Castle) {
            // A castle/manor's worth scales with how rich and varied its surroundings
            // are (a real, visitable place), on top of the flat castle bonus.
            bonus = CastleBonus + CastleCategoryBonus * poi.NearbyCategories
                                + CastlePointBonus * poi.NearbyPoints;
        } else {
            // A subtype override (e.g. artwork, memorial) beats the generic kind bonus.
            auto it = SubtypeBonus.find(poi.Subtype);
            bonus = (it != SubtypeBonus.end()) ? it->second : PoiBonus(poi.Kind);
        }
        if (wiki) {
            bonus += WikipediaBonus;
        }

        // Extras that apply to any kind: a photo to show, and heritage listing.
        if (!poi.PhotoUrl.empty()) {
            bonus += PhotoBonus;
        }
        if (poi.IsHeritage) {
            bonus += HeritageBonus;
        }
        return bonus;
    }

    TScoringConfig TScoringConfig::LoadFromFile(const std::string& path) {
        TScoringConfig cfg;  // start from defaults
        std::ifstream in(path);
        if (!in) {
            spdlog::warn("scoring: config {} not found, using defaults", path);
            return cfg;
        }
        try {
            // ignore_comments=true so the JSONC file (with // notes) parses.
            const nlohmann::json j = nlohmann::json::parse(in, nullptr, true, true);

            if (auto it = j.find("perMeter"); it != j.end()) {
                const auto& pm = *it;
                cfg.MajorHighwayPerMeter = pm.value("majorHighway", cfg.MajorHighwayPerMeter);
                cfg.MinorRoadPerMeter = pm.value("minorRoad", cfg.MinorRoadPerMeter);
                cfg.PathPerMeter = pm.value("path", cfg.PathPerMeter);
                cfg.AlongWaterPerMeter = pm.value("alongWater", cfg.AlongWaterPerMeter);
                cfg.ParkPerMeter = pm.value("park", cfg.ParkPerMeter);
                cfg.ForestPerMeter = pm.value("forest", cfg.ForestPerMeter);
            }
            cfg.RewalkRadiusMeters = j.value("rewalkRadiusMeters", cfg.RewalkRadiusMeters);
            cfg.RewalkScoreMultiplier = j.value("rewalkScoreMultiplier", cfg.RewalkScoreMultiplier);
            cfg.RevisitEdgePenalty = j.value("revisitEdgePenalty", cfg.RevisitEdgePenalty);

            if (auto it = j.find("poi"); it != j.end()) {
                const auto& p = *it;
                cfg.BelvedereBonus = p.value("belvedere", cfg.BelvedereBonus);
                cfg.CastleBonus = p.value("castle", cfg.CastleBonus);
                cfg.TouristAttractionBonus = p.value("touristAttraction", cfg.TouristAttractionBonus);
                cfg.DrinkingWaterBonus = p.value("drinkingWater", cfg.DrinkingWaterBonus);
                cfg.BeachBonus = p.value("beach", cfg.BeachBonus);
                cfg.ChurchBonus = p.value("church", cfg.ChurchBonus);
                cfg.OtherBonus = p.value("other", cfg.OtherBonus);
            }
            cfg.CastleCategoryBonus = j.value("castleCategoryBonus", cfg.CastleCategoryBonus);
            cfg.CastlePointBonus = j.value("castlePointBonus", cfg.CastlePointBonus);
            cfg.WikipediaBonus = j.value("wikipediaBonus", cfg.WikipediaBonus);
            cfg.PhotoBonus = j.value("photoBonus", cfg.PhotoBonus);
            cfg.HeritageBonus = j.value("heritageBonus", cfg.HeritageBonus);
            if (auto it = j.find("poiSubtype"); it != j.end() && it->is_object()) {
                for (const auto& [subtype, value] : it->items()) {
                    if (value.is_number()) {
                        cfg.SubtypeBonus[subtype] = value.get<double>();
                    }
                }
            }
            if (auto it = j.find("wikipediaEligibleKinds"); it != j.end() && it->is_array()) {
                std::set<EPoiKind> kinds;
                for (const auto& name : *it) {
                    if (name.is_string()) {
                        kinds.insert(PoiKindFromName(name.get<std::string>()));
                    }
                }
                cfg.WikipediaEligibleKinds = std::move(kinds);
            }
            if (auto it = j.find("poiCaps"); it != j.end()) {
                const auto& c = *it;
                cfg.DrinkingWaterMinSpacingMeters =
                    c.value("drinkingWaterMinSpacingMeters", cfg.DrinkingWaterMinSpacingMeters);
                cfg.BeachMinSpacingMeters = c.value("beachMinSpacingMeters", cfg.BeachMinSpacingMeters);
                cfg.ChurchMinSpacingMeters =
                    c.value("churchMinSpacingMeters", cfg.ChurchMinSpacingMeters);
            }
            cfg.PoiVisitRadiusMeters = j.value("poiVisitRadiusMeters", cfg.PoiVisitRadiusMeters);
            cfg.SolverCandidateSpreadMeters =
                j.value("solverCandidateSpreadMeters", cfg.SolverCandidateSpreadMeters);
            cfg.RoutePoiAnnotationRadiusMeters =
                j.value("routePoiAnnotationRadiusMeters", cfg.RoutePoiAnnotationRadiusMeters);
        } catch (const std::exception& e) {
            spdlog::warn("scoring: failed to parse {} ({}); using defaults", path, e.what());
            return TScoringConfig{};
        }
        return cfg;
    }
} // namespace NMoses
