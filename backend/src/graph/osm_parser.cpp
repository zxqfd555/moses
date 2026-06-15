#include "moses/graph/osm_parser.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <unordered_set>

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

        // Read a way's "geometry": [{lat,lon}, ...] into a point list.
        std::vector<TGeoPoint> ReadGeometry(const nlohmann::json& element) {
            std::vector<TGeoPoint> points;
            auto it = element.find("geometry");
            if (it == element.end() || !it->is_array()) {
                return points;
            }
            points.reserve(it->size());
            for (const auto& g : *it) {
                if (g.is_object() && g.contains("lat") && g.contains("lon")) {
                    points.push_back(TGeoPoint{g.at("lat").get<double>(), g.at("lon").get<double>()});
                }
            }
            return points;
        }

        TBoundingBox BoundsOf(const std::vector<TGeoPoint>& ring) {
            TBoundingBox box{90.0, 180.0, -90.0, -180.0};
            for (const TGeoPoint& p : ring) {
                box.Include(p);
            }
            return box;
        }

        // Ray-casting point-in-polygon over a closed ring (first/last need not match;
        // the ring is treated as implicitly closed).
        bool PointInRing(const TGeoPoint& p, const std::vector<TGeoPoint>& ring) {
            bool inside = false;
            const size_t n = ring.size();
            for (size_t i = 0, j = n - 1; i < n; j = i++) {
                const double yi = ring[i].Lat, xi = ring[i].Lon;
                const double yj = ring[j].Lat, xj = ring[j].Lon;
                const bool crosses = ((yi > p.Lat) != (yj > p.Lat)) &&
                                     (p.Lon < (xj - xi) * (p.Lat - yi) / (yj - yi) + xi);
                if (crosses) {
                    inside = !inside;
                }
            }
            return inside;
        }

        // A coarse spatial hash over points, used to test "is this edge near water?".
        class TPointGrid {
        public:
            explicit TPointGrid(double cellDeg) : CellDeg(cellDeg) {}

            void Add(const TGeoPoint& p) {
                Cells[Key(p)].push_back(p);
            }

            bool AnyWithin(const TGeoPoint& p, double meters) const {
                const int32_t cx = Cell(p.Lon);
                const int32_t cy = Cell(p.Lat);
                for (int32_t dy = -1; dy <= 1; ++dy) {
                    for (int32_t dx = -1; dx <= 1; ++dx) {
                        auto it = Cells.find(PackKey(cx + dx, cy + dy));
                        if (it == Cells.end()) {
                            continue;
                        }
                        for (const TGeoPoint& q : it->second) {
                            if (HaversineMeters(p, q) <= meters) {
                                return true;
                            }
                        }
                    }
                }
                return false;
            }

            // How many stored points lie within `meters` of p. The cell radius is
            // widened so the scan covers the full query radius (not just 1 cell).
            int CountWithin(const TGeoPoint& p, double meters) const {
                const int32_t cx = Cell(p.Lon);
                const int32_t cy = Cell(p.Lat);
                const int32_t reach =
                    static_cast<int32_t>(meters / (CellDeg * (M_PI / 180.0) * 6371000.0)) + 1;
                int count = 0;
                for (int32_t dy = -reach; dy <= reach; ++dy) {
                    for (int32_t dx = -reach; dx <= reach; ++dx) {
                        auto it = Cells.find(PackKey(cx + dx, cy + dy));
                        if (it == Cells.end()) {
                            continue;
                        }
                        for (const TGeoPoint& q : it->second) {
                            if (HaversineMeters(p, q) <= meters) {
                                ++count;
                            }
                        }
                    }
                }
                return count;
            }

        private:
            double CellDeg;
            std::unordered_map<int64_t, std::vector<TGeoPoint>> Cells;

            int32_t Cell(double v) const { return static_cast<int32_t>(std::floor(v / CellDeg)); }
            int64_t PackKey(int32_t cx, int32_t cy) const {
                return (static_cast<int64_t>(cx) << 32) ^ static_cast<uint32_t>(cy);
            }
            int64_t Key(const TGeoPoint& p) const { return PackKey(Cell(p.Lon), Cell(p.Lat)); }
        };

        // How close an edge midpoint must be to water to count as "along water".
        constexpr double WATER_PROXIMITY_M = 25.0;

        // Average of a point list — a good-enough centroid for a POI area's marker.
        TGeoPoint Centroid(const std::vector<TGeoPoint>& pts) {
            double lat = 0.0, lon = 0.0;
            for (const TGeoPoint& p : pts) {
                lat += p.Lat;
                lon += p.Lon;
            }
            const double n = static_cast<double>(pts.size());
            return TGeoPoint{lat / n, lon / n};
        }

        // Turn an OSM `wikipedia` tag value ("fr:Château de la Madeleine") into a
        // URL. Empty if the value is absent or malformed.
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

        // Assemble a TPoi from a classification plus the raw tags. The Wikipedia
        // bonus/links depend ONLY on a real `wikipedia` tag.
        TPoi BuildPoi(const TGeoPoint& loc, const nlohmann::json& tags,
                      const TPoiClassification& cls) {
            TPoi poi;
            poi.Location = loc;
            poi.Kind = cls.Kind;
            poi.Subtype = cls.Subtype;
            poi.Name = Tag(tags, "name");
            poi.Link = DerivePoiLink(tags);
            poi.WikipediaUrl = WikipediaUrlFromTag(Tag(tags, "wikipedia"));
            poi.OnWikipedia = !poi.WikipediaUrl.empty();
            return poi;
        }

        // Append a polyline to `out`, inserting extra points so consecutive samples
        // are at most `stepMeters` apart. Water geometry can have long segments;
        // densifying lets a simple vertex-proximity test stand in for a
        // (more expensive) point-to-segment test.
        void AppendDensified(const std::vector<TGeoPoint>& line, std::vector<TGeoPoint>& out,
                             double stepMeters) {
            if (line.empty()) {
                return;
            }
            out.push_back(line.front());
            for (size_t i = 0; i + 1 < line.size(); ++i) {
                const TGeoPoint& a = line[i];
                const TGeoPoint& b = line[i + 1];
                const int steps = static_cast<int>(HaversineMeters(a, b) / stepMeters);
                for (int s = 1; s <= steps; ++s) {
                    const double t = static_cast<double>(s) / (steps + 1);
                    out.push_back(TGeoPoint{a.Lat + (b.Lat - a.Lat) * t, a.Lon + (b.Lon - a.Lon) * t});
                }
                out.push_back(b);
            }
        }
    } // namespace

    EWayKind ClassifyHighway(const std::string& v) {
        // Big through-roads.
        if (v == "motorway" || v == "motorway_link" || v == "trunk" || v == "trunk_link" ||
            v == "primary" || v == "primary_link" || v == "secondary" || v == "secondary_link") {
            return EWayKind::MajorHighway;
        }
        // Small roads where cars may drive.
        if (v == "tertiary" || v == "tertiary_link" || v == "unclassified" || v == "residential" ||
            v == "living_street" || v == "service" || v == "road") {
            return EWayKind::MinorRoad;
        }
        // Car-free ways.
        if (v == "footway" || v == "path" || v == "pedestrian" || v == "track" || v == "steps" ||
            v == "bridleway" || v == "cycleway" || v == "corridor") {
            return EWayKind::Path;
        }
        return EWayKind::Unknown;
    }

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

    std::optional<std::string> ClassifyAmenityNode(const nlohmann::json& tags) {
        const std::string amenity = Tag(tags, "amenity");
        const std::string natural = Tag(tags, "natural");
        const std::string manMade = Tag(tags, "man_made");
        const std::string leisure = Tag(tags, "leisure");

        // All water sources normalise to a single "water" subtype for one map icon.
        if (amenity == "drinking_water" || amenity == "fountain" || natural == "spring" ||
            manMade == "water_well" || manMade == "water_tap") {
            return "water";
        }
        if (amenity == "toilets") {
            return "toilets";
        }
        if (amenity == "picnic_table" || leisure == "picnic_table") {
            return "picnic_table";
        }
        return std::nullopt;
    }

    void TOsmParser::AddOverpassJson(const nlohmann::json& root) {
        auto elementsIt = root.find("elements");
        if (elementsIt == root.end() || !elementsIt->is_array()) {
            return;
        }

        for (const auto& el : *elementsIt) {
            const std::string type = el.value("type", "");
            const nlohmann::json& tags = el.contains("tags") ? el.at("tags") : nlohmann::json::object();

            if (type == "node") {
                if (!el.contains("lat") || !el.contains("lon")) {
                    continue;
                }
                const TGeoPoint loc{el.at("lat").get<double>(), el.at("lon").get<double>()};
                if (auto cls = ClassifyPoiNode(tags)) {
                    Pois.push_back(BuildPoi(loc, tags, *cls));
                }
                // A node can be both a scored POI and an amenity (e.g. a fountain).
                if (auto amenity = ClassifyAmenityNode(tags)) {
                    TPoi a;
                    a.Location = loc;
                    a.Kind = EPoiKind::Other;  // amenities are display-only, not scored
                    a.Subtype = *amenity;
                    a.Name = Tag(tags, "name");
                    Amenities.push_back(std::move(a));
                }
                continue;
            }

            if (type != "way") {
                continue;
            }

            // Highways become routable segments.
            const std::string highway = Tag(tags, "highway");
            if (!highway.empty()) {
                std::vector<TGeoPoint> geom = ReadGeometry(el);
                if (geom.size() >= 2) {
                    Highways.push_back(THighway{ClassifyHighway(highway), std::move(geom)});
                }
                continue;
            }

            // Water features contribute vertices used for the "along water" bonus.
            const std::string waterway = Tag(tags, "waterway");
            const std::string natural = Tag(tags, "natural");
            if (waterway == "river" || waterway == "stream" || waterway == "canal" ||
                waterway == "riverbank" || natural == "water" || natural == "coastline") {
                AppendDensified(ReadGeometry(el), WaterVertices, 15.0);
                continue;
            }

            // Parks / forests become polygons for the "in park" bonus.
            const std::string leisure = Tag(tags, "leisure");
            const std::string landuse = Tag(tags, "landuse");
            if (leisure == "park" || leisure == "nature_reserve" || leisure == "garden" ||
                landuse == "forest" || landuse == "recreation_ground" || landuse == "meadow" ||
                natural == "wood") {
                std::vector<TGeoPoint> ring = ReadGeometry(el);
                if (ring.size() >= 3) {
                    TBoundingBox bounds = BoundsOf(ring);
                    const bool isForest = (landuse == "forest" || natural == "wood");
                    ParkRings.push_back(TPolygon{std::move(ring), bounds, isForest});
                }
                continue;
            }

            // Other tagged ways may be POIs or amenities mapped as AREAS rather than
            // single nodes (castles, churches, attractions, museums...). Represent
            // them by their centroid so they show up like node POIs.
            const std::vector<TGeoPoint> geom = ReadGeometry(el);
            if (geom.empty()) {
                continue;
            }
            const TGeoPoint centroid = Centroid(geom);
            if (auto cls = ClassifyPoiNode(tags)) {
                Pois.push_back(BuildPoi(centroid, tags, *cls));
            }
            if (auto amenity = ClassifyAmenityNode(tags)) {
                TPoi a;
                a.Location = centroid;
                a.Kind = EPoiKind::Other;
                a.Subtype = *amenity;
                a.Name = Tag(tags, "name");
                Amenities.push_back(std::move(a));
            }
        }
    }

    TGraph TOsmParser::Build(double castleAccessRadiusM, int castleMinNearby) const {
        // Index water vertices for fast proximity queries (~55 m cells).
        TPointGrid waterGrid(0.0005);
        for (const TGeoPoint& p : WaterVertices) {
            waterGrid.Add(p);
        }

        // Index every marked point (POIs + amenities) to judge castle accessibility.
        TPointGrid markedGrid(0.003);
        for (const TPoi& poi : Pois) {
            markedGrid.Add(poi.Location);
        }
        for (const TPoi& amenity : Amenities) {
            markedGrid.Add(amenity.Location);
        }

        TGraphBuilder builder;

        for (const THighway& way : Highways) {
            for (size_t i = 0; i + 1 < way.Geometry.size(); ++i) {
                const TGeoPoint& a = way.Geometry[i];
                const TGeoPoint& b = way.Geometry[i + 1];
                const TGeoPoint mid{(a.Lat + b.Lat) / 2.0, (a.Lon + b.Lon) / 2.0};

                TWayAttributes attrs;
                attrs.AlongWater = !WaterVertices.empty() && waterGrid.AnyWithin(mid, WATER_PROXIMITY_M);
                for (const TPolygon& park : ParkRings) {
                    if (park.Bounds.Contains(mid) && PointInRing(mid, park.Ring)) {
                        attrs.InPark = true;
                        if (park.IsForest) {
                            attrs.InForest = true;
                        }
                        // Keep scanning only until we know both facts.
                        if (attrs.InForest) {
                            break;
                        }
                    }
                }

                const uint32_t na = builder.AddNode(a);
                const uint32_t nb = builder.AddNode(b);
                builder.AddEdge(na, nb, way.Kind, attrs);
            }
        }

        for (const TPoi& poi : Pois) {
            if (poi.Kind == EPoiKind::Castle) {
                // CountWithin includes the castle itself, so require minNearby + 1.
                const int nearby = markedGrid.CountWithin(poi.Location, castleAccessRadiusM);
                if (nearby < castleMinNearby + 1) {
                    continue;  // looks private / inaccessible — skip it
                }
            }
            builder.AddPoi(poi);
        }
        for (const TPoi& amenity : Amenities) {
            builder.AddAmenity(amenity);
        }

        return builder.Build();
    }
} // namespace NMoses
