#include "moses/graph/poi_factory.h"

#include <algorithm>
#include <string>
#include <utility>

#include "moses/graph/osm_parser.h"  // TPoiClassification, ClassifyPoiNode, DerivePoiLink

namespace NMoses {
    namespace {
        // Safe tag lookup: returns "" when the key is absent.
        std::string Tag(const nlohmann::json& tags, const char* key) {
            if (!tags.is_object()) {
                return "";
            }
            auto it = tags.find(key);
            return (it != tags.end() && it->is_string()) ? it->get<std::string>() : "";
        }

        // Turn an OSM `wikipedia` tag value ("fr:Château de la Madeleine") into a URL.
        // Empty if the value is absent or malformed.
        std::string WikipediaUrlFromTag(const std::string& wp) {
            if (wp.empty()) {
                return "";
            }
            const auto colon = wp.find(':');
            if (colon == std::string::npos) {
                return "";
            }
            std::string lang = wp.substr(0, colon);
            std::string title = wp.substr(colon + 1);
            std::replace(title.begin(), title.end(), ' ', '_');  // Wikipedia uses underscores
            return "https://" + lang + ".wikipedia.org/wiki/" + title;
        }

        // If `ref` names a SINGLE Commons file ("File:Foo.jpg" or a
        // "…/wiki/File:Foo.jpg" page URL), return a direct, <img>-usable URL via the
        // Special:FilePath redirect. Returns "" for anything else — notably a
        // `Category:…` value, which is a *gallery* of many images, not one photo we
        // can link to offline.
        std::string CommonsFileUrl(const std::string& ref) {
            const std::string marker = "File:";
            const auto p = ref.find(marker);
            if (p == std::string::npos) {
                return "";
            }
            std::string file = ref.substr(p + marker.size());
            std::replace(file.begin(), file.end(), ' ', '_');  // Commons treats _ == space
            return "https://commons.wikimedia.org/wiki/Special:FilePath/" + file;
        }

        // A direct, <img>-usable photo URL from the tags, or "" if none. Prefers an
        // explicit `image`: a plain http URL is used as-is, a Commons File: page is
        // converted, but any other Commons wiki page (e.g. a Category) is rejected.
        // Falls back to a `wikimedia_commons` File: reference.
        std::string DerivePhotoUrl(const nlohmann::json& tags) {
            const std::string image = Tag(tags, "image");
            if (!image.empty()) {
                if (image.find("/wiki/") != std::string::npos) {
                    // A Commons wiki page: usable only if it points at a single File:.
                    if (std::string url = CommonsFileUrl(image); !url.empty()) {
                        return url;
                    }
                    // Otherwise (Category/gallery/other) fall through to other sources.
                } else {
                    return image;  // a plain direct image URL
                }
            }
            return CommonsFileUrl(Tag(tags, "wikimedia_commons"));
        }

        // Assemble a TPoi from a classification plus the raw tags. The Wikipedia
        // bonus/links depend ONLY on a real `wikipedia` tag.
        TPoi BuildPoi(const TGeoPoint& loc, const nlohmann::json& tags,
                      const TPoiClassification& cls) {
            TPoi poi;
            poi.Location = loc;
            poi.Kind = cls.Kind;
            poi.Subtype = cls.Subtype;
            poi.Name = Tag(tags, "name");
            poi.Description = Tag(tags, "description");
            poi.Link = DerivePoiLink(tags);
            poi.WikipediaUrl = WikipediaUrlFromTag(Tag(tags, "wikipedia"));
            poi.OnWikipedia = !poi.WikipediaUrl.empty();
            poi.PhotoUrl = DerivePhotoUrl(tags);
            poi.IsHeritage = !Tag(tags, "heritage").empty();
            return poi;
        }

        // Default POI: present in the world, kept unconditionally.
        class TDefaultPoi : public IPoi {
        public:
            explicit TDefaultPoi(TPoi poi) : Poi(std::move(poi)) {}
            const TPoi& Data() const override { return Poi; }

        protected:
            TPoi Poi;
        };

        // Castle / manor / fortress. Whether it is kept is decided by the graph builder
        // from its surroundings; what it contributes here is whether the place itself
        // documents that visitors are welcome (opening hours or an entry fee), which
        // short-circuits the surroundings check.
        class TCastlePoi : public TDefaultPoi {
        public:
            TCastlePoi(TPoi poi, bool hasOpeningHours, bool hasFee)
                : TDefaultPoi(std::move(poi))
                , HasVisitor(hasOpeningHours || hasFee) {}

            bool HasVisitorAccess() const override { return HasVisitor; }

        private:
            bool HasVisitor = false;
        };
    } // namespace

    std::string_view PoiCategory(const TPoi& poi) {
        switch (poi.Kind) {
            case EPoiKind::Castle:            return "castle";
            case EPoiKind::Church:            return "church";
            case EPoiKind::Belvedere:         return "viewpoint";
            case EPoiKind::TouristAttraction: return "attraction";
            case EPoiKind::Beach:             return "beach";
            case EPoiKind::DrinkingWater:     return "water";
            case EPoiKind::Other:
                // The subtype carries the real category (memorial, museum, artwork,
                // garden, …; for amenities it is water / toilets / picnic_table).
                return poi.Subtype.empty() ? std::string_view("other")
                                           : std::string_view(poi.Subtype);
        }
        return "other";
    }

    std::unique_ptr<IPoi> CreatePoi(const TGeoPoint& loc, const nlohmann::json& tags) {
        std::optional<TPoiClassification> cls = ClassifyPoiNode(tags);
        if (!cls) {
            return nullptr;
        }
        TPoi poi = BuildPoi(loc, tags, *cls);
        if (cls->Kind == EPoiKind::Castle) {
            // "Open" = someone documented hours to get in. Accept the visitor-specific
            // variant too (`opening_hours:visitors`), common on castles and museums.
            const bool hasHours = !Tag(tags, "opening_hours").empty() ||
                                  !Tag(tags, "opening_hours:visitors").empty();
            // A stated entry fee (any value, even "no") also implies it's visitable.
            const bool hasFee = !Tag(tags, "fee").empty();
            return std::make_unique<TCastlePoi>(std::move(poi), hasHours, hasFee);
        }
        return std::make_unique<TDefaultPoi>(std::move(poi));
    }

    // --- POI classification helpers (declared in osm_parser.h) ---

    std::optional<TPoiClassification> ClassifyPoiNode(const nlohmann::json& tags) {
        const std::string tourism = Tag(tags, "tourism");
        const std::string historic = Tag(tags, "historic");
        const std::string natural = Tag(tags, "natural");
        const std::string amenity = Tag(tags, "amenity");
        const std::string manMade = Tag(tags, "man_made");
        const std::string leisure = Tag(tags, "leisure");
        const std::string building = Tag(tags, "building");

        // Most specific / highest value first. The subtype is the OSM value that
        // matched, so the map can show "Monument" instead of a generic "other".
        if (historic == "castle" || !Tag(tags, "castle_type").empty()) {
            return TPoiClassification{EPoiKind::Castle, "castle"};
        }
        // Fortresses, forts and manors/estates are castles for our purposes (same
        // diversity scoring and accessibility rule).
        if (historic == "fort" || historic == "fortress" || historic == "city_gate" ||
            historic == "manor") {
            return TPoiClassification{EPoiKind::Castle, historic};
        }
        if (amenity == "place_of_worship" || building == "church" || building == "chapel" ||
            building == "cathedral" || historic == "church") {
            return TPoiClassification{EPoiKind::Church, "church"};
        }
        if (tourism == "viewpoint") {
            return TPoiClassification{EPoiKind::Belvedere, "viewpoint"};
        }
        if (natural == "peak") {
            return TPoiClassification{EPoiKind::Belvedere, "peak"};
        }
        if (tourism == "attraction") {
            return TPoiClassification{EPoiKind::TouristAttraction, "attraction"};
        }
        if (natural == "beach") {
            return TPoiClassification{EPoiKind::Beach, "beach"};
        }
        if (amenity == "drinking_water" || natural == "spring" || manMade == "water_well" ||
            amenity == "fountain") {
            const std::string subtype = !amenity.empty() ? amenity : (natural == "spring" ? "spring" : "water_well");
            return TPoiClassification{EPoiKind::DrinkingWater, subtype};
        }
        // Other things worth a detour on a weekend hike — keep the precise subtype.
        if (tourism == "museum" || tourism == "artwork" || tourism == "gallery" ||
            tourism == "picnic_site") {
            return TPoiClassification{EPoiKind::Other, tourism};
        }
        if (historic == "monument" || historic == "memorial" || historic == "ruins" ||
            historic == "monastery" || historic == "archaeological_site") {
            return TPoiClassification{EPoiKind::Other, historic};
        }
        if (leisure == "garden") {
            return TPoiClassification{EPoiKind::Other, "garden"};
        }
        return std::nullopt;
    }

    std::string DerivePoiLink(const nlohmann::json& tags) {
        // Prefer an explicit website, then Wikipedia, then Wikidata.
        const std::string website = Tag(tags, "website");
        if (!website.empty()) {
            return website;
        }
        const std::string url = Tag(tags, "url");
        if (!url.empty()) {
            return url;
        }
        const std::string wikipedia = WikipediaUrlFromTag(Tag(tags, "wikipedia"));
        if (!wikipedia.empty()) {
            return wikipedia;
        }
        const std::string wikidata = Tag(tags, "wikidata");
        if (!wikidata.empty()) {
            return "https://www.wikidata.org/wiki/" + wikidata;
        }
        return "";
    }
} // namespace NMoses
