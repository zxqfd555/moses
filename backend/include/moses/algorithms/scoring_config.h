#pragma once

#include <set>
#include <string>

#include "moses/formats/poi.h"
#include "moses/formats/way.h"

namespace NMoses {
    // All tunable scoring weights, loaded from config/scoring.json. Defaults here
    // mirror that file so the scorer works even if the file is missing.
    struct TScoringConfig {
        // Per-meter weights (points per meter). These add up when several apply.
        double MajorHighwayPerMeter = 1.0;
        double MinorRoadPerMeter = 3.0;
        double PathPerMeter = 6.0;
        double AlongWaterPerMeter = 1.0;
        double ParkPerMeter = 1.0;

        // Re-walking the same ground earns its meters this multiplier (0 = nothing).
        double RewalkRadiusMeters = 10.0;
        double RewalkScoreMultiplier = 0.0;

        // POI bonuses.
        double BelvedereBonus = 500.0;
        double CastleBonus = 1000.0;
        double TouristAttractionBonus = 600.0;
        double DrinkingWaterBonus = 150.0;
        double BeachBonus = 1000.0;
        double ChurchBonus = 300.0;
        double OtherBonus = 500.0;

        // A POI linked to a Wikipedia/Wikidata article is a known, noteworthy place
        // and earns this on top of its kind bonus (churches are a special case
        // below: a Wikipedia church is worth ChurchWikipediaBonus outright).
        double WikipediaBonus = 700.0;
        double ChurchWikipediaBonus = 900.0;

        // POI kinds that the Wikipedia treatment applies to. A kind NOT in this set
        // earns NO Wikipedia bonus and shows NO clickable Wikipedia link, even when
        // it carries a real `wikipedia` tag. Drinking-water fountains are excluded
        // on purpose: they are conveniences, not sights worth a detour. Defaults to
        // every kind except DrinkingWater; override via "wikipediaEligibleKinds".
        std::set<EPoiKind> WikipediaEligibleKinds = {
            EPoiKind::Belvedere, EPoiKind::Castle, EPoiKind::TouristAttraction,
            EPoiKind::Beach,     EPoiKind::Church, EPoiKind::Other,
        };

        // True iff the Wikipedia bonus and Wikipedia link apply to this kind.
        bool IsWikipediaEligible(EPoiKind kind) const {
            return WikipediaEligibleKinds.count(kind) > 0;
        }

        // Minimum spacing before a capped POI kind can score again.
        double DrinkingWaterMinSpacingMeters = 3000.0;
        double BeachMinSpacingMeters = 10000.0;
        double ChurchMinSpacingMeters = 5000.0;

        // How close the route must pass a POI to "visit" it (for SCORING).
        double PoiVisitRadiusMeters = 60.0;

        // How close the finished route must pass a POI to put its icon on the map
        // (for DISPLAY only — does not affect scoring). A bit above the scoring
        // radius (which applies spacing caps) so we show EVERY point you walk past,
        // uncapped, plus a little tolerance for off-centre mapped areas — but not
        // things well off the route. The solver only detours to POIs within the
        // scoring radius, so this never has to "explain" a far-away spur.
        double RoutePoiAnnotationRadiusMeters = 80.0;

        // Per-meter score for one edge, summing the base surface weight and any
        // additive attribute bonuses.
        double PerMeterScore(EWayKind kind, const TWayAttributes& attrs) const;

        // Default (config-file) bonus for a POI kind.
        double PoiBonus(EPoiKind kind) const;

        // Bonus for a concrete POI: its kind bonus plus the Wikipedia bonus, with
        // the church special case (a Wikipedia church is worth ChurchWikipediaBonus
        // outright). Does NOT apply extra-place overrides — the caller handles those.
        double PoiBonus(const TPoi& poi) const;

        // The highest per-meter score achievable (path + water + park). Used as an
        // admissible bound for the attractiveness A* heuristic in solver 2.
        double MaxPerMeterScore() const {
            return PathPerMeter + AlongWaterPerMeter + ParkPerMeter;
        }

        // Load from a JSONC file (comments allowed). Returns defaults on any error.
        static TScoringConfig LoadFromFile(const std::string& path);
    };
} // namespace NMoses
