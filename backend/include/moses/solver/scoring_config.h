#pragma once

#include <map>
#include <set>
#include <string>

#include "moses/formats/poi.h"
#include "moses/formats/way.h"

namespace NMoses {
    // All tunable scoring weights, loaded from config/scoring.json. Defaults here
    // mirror that file so the scorer works even if the file is missing.
    struct TScoringConfig {
        // Per-meter weights (points per meter). These add up when several apply.
        // NB: the solver's A* treats these as "speeds" (edge cost = length / score),
        // so a higher score is a faster, preferred way. Park and forest are mutually
        // exclusive flags (a forest is not also counted as a park), worth the same.
        double MajorHighwayPerMeter = 1.0;
        double MinorRoadPerMeter = 3.0;
        double PathPerMeter = 5.0;
        double AlongWaterPerMeter = 1.0;
        double ParkPerMeter = 2.0;
        double ForestPerMeter = 2.0;

        // Re-walking the same ground earns its meters this multiplier (0 = nothing).
        double RewalkRadiusMeters = 10.0;
        double RewalkScoreMultiplier = 0.0;

        // When the solver routes a multi-leg trip, an edge already walked earlier on
        // the SAME route costs this many times more to traverse again. It does not
        // forbid re-use (a sole bridge still works), just steers the return leg onto
        // fresh ground — so a loop doesn't retrace its outbound path. Routing-time
        // only; unrelated to RewalkScoreMultiplier (which is about the final score).
        double RevisitEdgePenalty = 10.0;

        // POI bonuses.
        double BelvedereBonus = 500.0;
        double CastleBonus = 1000.0;
        double TouristAttractionBonus = 600.0;
        double DrinkingWaterBonus = 150.0;
        double BeachBonus = 1000.0;
        double ChurchBonus = 650.0;
        double OtherBonus = 500.0;

        // A castle/manor also earns for its surroundings (computed at build time):
        // this much per DISTINCT nearby point category and per nearby point. Rewards
        // castles that sit in a rich, visitable cluster over isolated ones.
        double CastleCategoryBonus = 50.0;
        double CastlePointBonus = 10.0;

        // A POI linked to a Wikipedia article is a known, noteworthy place and earns
        // this on top of its kind bonus.
        double WikipediaBonus = 150.0;

        // Added on top of the base bonus when the object carries a photo (a place we
        // can show the hiker) or is a listed heritage monument (extra significance).
        double PhotoBonus = 50.0;
        double HeritageBonus = 150.0;

        // Per-OSM-subtype bonus overrides. When a POI's Subtype is a key here, this
        // value REPLACES the generic kind bonus (e.g. an "artwork" or "memorial",
        // both kind Other, is worth this instead of OtherBonus). Loaded from the
        // "poiSubtype" object in scoring.json.
        std::map<std::string, double> SubtypeBonus = {
            {"artwork", 200.0},
            {"memorial", 200.0},
        };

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

        // Solver candidate diversification. After taking the MaxCandidatePois
        // highest-bonus POIs as possible stops, the solver adds up to that many MORE
        // POIs chosen for spatial spread: it walks the remaining POIs and keeps one
        // only if it lies at least this far from every already-selected candidate.
        // Stops the route enumeration from being confined to one high-value cluster
        // (which yields few distinct routes). See TPoiCombinationFinder.
        double SolverCandidateSpreadMeters = 2000.0;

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

        // Bonus for a concrete POI: its base bonus (kind, or subtype override, or for
        // a castle the kind bonus plus its surroundings diversity) plus Wikipedia,
        // photo and heritage add-ons. Does NOT apply extra-place overrides — the
        // caller handles those.
        double PoiBonus(const TPoi& poi) const;

        // The highest per-meter score achievable (path, along water, and in the
        // greener of park/forest — they don't stack). MUST stay an upper bound on any
        // edge's score, or the A* heuristic (straight-line / this) would overestimate
        // and could return non-optimal "fastest" routes. Used in solver 2.
        double MaxPerMeterScore() const {
            const double green = ParkPerMeter > ForestPerMeter ? ParkPerMeter : ForestPerMeter;
            return PathPerMeter + AlongWaterPerMeter + green;
        }

        // Load from a JSONC file (comments allowed). Returns defaults on any error.
        static TScoringConfig LoadFromFile(const std::string& path);
    };
} // namespace NMoses
