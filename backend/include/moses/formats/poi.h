#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "moses/util/geo.h"

namespace NMoses {
    // Kinds of points of interest we reward a route for passing. The bonus values
    // live in config/scoring.json; "Other" is the catch-all default.
    enum class EPoiKind {
        Belvedere,          // viewpoint
        Castle,             // castle
        TouristAttraction,  // tourism attraction
        DrinkingWater,      // fountain or spring (capped: once per few km)
        Beach,              // beach (capped: once per ~10 km)
        Church,             // place of worship (capped: once per 5 km)
        Other,              // anything else interesting
    };

    struct TPoi {
        TGeoPoint Location;
        EPoiKind Kind = EPoiKind::Other;
        std::string Name;

        // The specific OSM value that classified this POI (e.g. "monument",
        // "artwork", "viewpoint", "spring"). It is what makes an otherwise generic
        // "other" point understandable on the map.
        std::string Subtype;

        // Free-text blurb from the OSM `description` tag, if any. Shown in the map
        // popup so the hiker gets a sentence about the place.
        std::string Description;

        // Optional "learn more" link (website / wikipedia / wikidata), for the map
        // popup. NOT used for the Wikipedia bonus or the card links.
        std::string Link;

        // The Wikipedia article URL, set ONLY when the OSM `wikipedia` tag is
        // present (not wikidata, not a website). This — and only this — drives the
        // Wikipedia scoring bonus and the clickable links in the route card.
        std::string WikipediaUrl;

        // True iff WikipediaUrl is set (i.e. a real Wikipedia article).
        bool OnWikipedia = false;

        // A direct image URL for this place (OSM `image`, or a Wikimedia Commons
        // file resolved to a FilePath URL). Shown in the map popup behind the emoji
        // and worth the photo bonus when present.
        std::string PhotoUrl;

        // True iff the object is a listed heritage monument (OSM `heritage` tag).
        // Worth the heritage bonus.
        bool IsHeritage = false;

        // Surroundings of a castle/manor, computed at graph-build time: how many
        // DISTINCT point categories, and how many points in total, lie within the
        // castle-access radius. Drive the castle diversity bonus (50/category +
        // 10/point) and the accessibility check. Zero for every other kind.
        int NearbyCategories = 0;
        int NearbyPoints = 0;

        // Set only for "extra places" loaded from the database, which carry an
        // explicit bonus (possibly negative). When present it overrides the
        // config bonus for this POI's kind.
        std::optional<double> OverrideBonus;
    };

    inline EPoiKind PoiKindFromName(std::string_view name) {
        if (name == "belvedere") return EPoiKind::Belvedere;
        if (name == "castle") return EPoiKind::Castle;
        if (name == "touristAttraction") return EPoiKind::TouristAttraction;
        if (name == "drinkingWater") return EPoiKind::DrinkingWater;
        if (name == "beach") return EPoiKind::Beach;
        if (name == "church") return EPoiKind::Church;
        return EPoiKind::Other;
    }

    inline std::string_view PoiKindName(EPoiKind kind) {
        switch (kind) {
            case EPoiKind::Belvedere:         return "belvedere";
            case EPoiKind::Castle:            return "castle";
            case EPoiKind::TouristAttraction: return "touristAttraction";
            case EPoiKind::DrinkingWater:     return "drinkingWater";
            case EPoiKind::Beach:             return "beach";
            case EPoiKind::Church:            return "church";
            case EPoiKind::Other:             return "other";
        }
        return "other";
    }
} // namespace NMoses
