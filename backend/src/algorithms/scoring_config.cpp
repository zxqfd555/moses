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
        if (attrs.InPark) {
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
        // A church on Wikipedia is worth a fixed, higher amount rather than the
        // generic stack (per the product spec: 300 normally, 900 on Wikipedia).
        if (poi.Kind == EPoiKind::Church) {
            return wiki ? ChurchWikipediaBonus : ChurchBonus;
        }
        double bonus = PoiBonus(poi.Kind);
        if (wiki) {
            bonus += WikipediaBonus;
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
            }
            cfg.RewalkRadiusMeters = j.value("rewalkRadiusMeters", cfg.RewalkRadiusMeters);
            cfg.RewalkScoreMultiplier = j.value("rewalkScoreMultiplier", cfg.RewalkScoreMultiplier);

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
            cfg.WikipediaBonus = j.value("wikipediaBonus", cfg.WikipediaBonus);
            cfg.ChurchWikipediaBonus = j.value("churchWikipediaBonus", cfg.ChurchWikipediaBonus);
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
            cfg.RoutePoiAnnotationRadiusMeters =
                j.value("routePoiAnnotationRadiusMeters", cfg.RoutePoiAnnotationRadiusMeters);
        } catch (const std::exception& e) {
            spdlog::warn("scoring: failed to parse {} ({}); using defaults", path, e.what());
            return TScoringConfig{};
        }
        return cfg;
    }
} // namespace NMoses
