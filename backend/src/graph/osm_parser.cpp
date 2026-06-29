#include "moses/graph/osm_parser.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include <spdlog/spdlog.h>

#include "moses/util/proximity.h"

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

    // ClassifyPoiNode / DerivePoiLink now live in poi_factory.cpp (they back the POI
    // factory); their declarations stay in osm_parser.h.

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
                if (auto poi = CreatePoi(loc, tags)) {
                    Pois.push_back(std::move(poi));
                }
                // A node can be both a scored POI and an amenity (e.g. a fountain).
                if (auto amenity = ClassifyAmenityNode(tags)) {
                    TPoi a;
                    a.Location = loc;
                    a.Kind = EPoiKind::Other;  // amenities are display-only, not scored
                    a.Subtype = *amenity;
                    a.Name = Tag(tags, "name");
                    a.Description = Tag(tags, "description");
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
            if (auto poi = CreatePoi(centroid, tags)) {
                Pois.push_back(std::move(poi));
            }
            if (auto amenity = ClassifyAmenityNode(tags)) {
                TPoi a;
                a.Location = centroid;
                a.Kind = EPoiKind::Other;
                a.Subtype = *amenity;
                a.Name = Tag(tags, "name");
                a.Description = Tag(tags, "description");
                Amenities.push_back(std::move(a));
            }
        }
    }

    TGraph TOsmParser::Build(double castleAccessRadiusM, int castleMinCategories,
                             int castleMinCategoriesWithToilets, int castleMinPoints) const {
        // Index water vertices for fast proximity queries (~55 m cells).
        TProximityGrid waterGrid(0.0005);
        for (const TGeoPoint& p : WaterVertices) {
            waterGrid.Add(p);
        }

        // Every marked point (POIs + amenities) with its coarse category, used to
        // gauge a castle's surroundings. De-duplicated by (category, location) so a
        // fountain mapped as both a POI and an amenity isn't double-counted.
        struct TMarked {
            TGeoPoint Loc;
            std::string_view Cat;
        };
        std::vector<TMarked> marked;
        std::unordered_set<std::string> seenMarked;
        auto addMarked = [&](const TPoi& p) {
            const std::string_view cat = PoiCategory(p);
            std::string key = std::string(cat) + "|" +
                              std::to_string(std::llround(p.Location.Lat * 1e6)) + "|" +
                              std::to_string(std::llround(p.Location.Lon * 1e6));
            if (seenMarked.insert(std::move(key)).second) {
                marked.push_back({p.Location, cat});
            }
        };
        for (const auto& poi : Pois) {
            addMarked(poi->Data());
        }
        for (const TPoi& amenity : Amenities) {
            addMarked(amenity);
        }

        // Spatial index over park/forest rings: each segment midpoint must know whether
        // it lies inside any ring, but scanning all rings (~10k) per segment (millions of
        // them) is billions of bbox checks. Bucket each ring into the grid cells its bbox
        // spans, then a midpoint tests only the rings in its own cell.
        constexpr double kRingCellDeg = 0.01;  // ~1.1 km lat
        const auto ringCell = [](double lat, double lon) {
            const int32_t cx = static_cast<int32_t>(std::floor(lon / kRingCellDeg));
            const int32_t cy = static_cast<int32_t>(std::floor(lat / kRingCellDeg));
            return (static_cast<int64_t>(cx) << 32) ^ static_cast<uint32_t>(cy);
        };
        std::unordered_map<int64_t, std::vector<uint32_t>> ringGrid;
        for (uint32_t r = 0; r < ParkRings.size(); ++r) {
            const TBoundingBox& bb = ParkRings[r].Bounds;
            const int32_t x0 = static_cast<int32_t>(std::floor(bb.MinLon / kRingCellDeg));
            const int32_t x1 = static_cast<int32_t>(std::floor(bb.MaxLon / kRingCellDeg));
            const int32_t y0 = static_cast<int32_t>(std::floor(bb.MinLat / kRingCellDeg));
            const int32_t y1 = static_cast<int32_t>(std::floor(bb.MaxLat / kRingCellDeg));
            for (int32_t cx = x0; cx <= x1; ++cx) {
                for (int32_t cy = y0; cy <= y1; ++cy) {
                    ringGrid[(static_cast<int64_t>(cx) << 32) ^ static_cast<uint32_t>(cy)].push_back(r);
                }
            }
        }

        TGraphBuilder builder;

        for (const THighway& way : Highways) {
            for (size_t i = 0; i + 1 < way.Geometry.size(); ++i) {
                const TGeoPoint& a = way.Geometry[i];
                const TGeoPoint& b = way.Geometry[i + 1];
                const TGeoPoint mid{(a.Lat + b.Lat) / 2.0, (a.Lon + b.Lon) / 2.0};

                TWayAttributes attrs;
                attrs.AlongWater = !WaterVertices.empty() && waterGrid.AnyWithin(mid, WATER_PROXIMITY_M);
                // Forest and park are mutually exclusive for scoring (each worth the
                // same): a forest takes precedence over a plain park. Only the rings in
                // the midpoint's grid cell can contain it (bit-identical to scanning all,
                // since forest precedence is order-independent).
                bool inForest = false, inPark = false;
                auto cellIt = ringGrid.find(ringCell(mid.Lat, mid.Lon));
                if (cellIt != ringGrid.end()) {
                    for (uint32_t r : cellIt->second) {
                        const TPolygon& park = ParkRings[r];
                        if (park.Bounds.Contains(mid) && PointInRing(mid, park.Ring)) {
                            if (park.IsForest) {
                                inForest = true;
                                break;  // forest is the strongest signal — done
                            }
                            inPark = true;
                        }
                    }
                }
                attrs.InForest = inForest;
                attrs.InPark = inPark && !inForest;

                const uint32_t na = builder.AddNode(a);
                const uint32_t nb = builder.AddNode(b);
                builder.AddEdge(na, nb, way.Kind, attrs);
            }
        }

        for (const auto& poi : Pois) {
            TPoi data = poi->Data();
            if (data.Kind == EPoiKind::Castle) {
                // Measure the surroundings: distinct categories, total points, toilets.
                std::unordered_set<std::string_view> cats;
                int points = 0;
                bool hasToilets = false;
                for (const TMarked& m : marked) {
                    if (HaversineMeters(data.Location, m.Loc) <= castleAccessRadiusM) {
                        cats.insert(m.Cat);
                        ++points;
                        if (m.Cat == "toilets") {
                            hasToilets = true;
                        }
                    }
                }
                data.NearbyCategories = static_cast<int>(cats.size());
                data.NearbyPoints = points;
                // Keep it only if it looks visitable: documents visitor access, OR its
                // surroundings are varied / busy enough.
                const bool keep =
                    poi->HasVisitorAccess() || data.NearbyCategories >= castleMinCategories ||
                    (data.NearbyCategories >= castleMinCategoriesWithToilets && hasToilets) ||
                    data.NearbyPoints >= castleMinPoints;
                if (!keep) {
                    continue;  // looks private / isolated — don't make solvers chase it
                }
            }
            builder.AddPoi(data);
        }
        for (const TPoi& amenity : Amenities) {
            builder.AddAmenity(amenity);
        }

        return builder.Build(0.002, PruneDeadEnds);
    }

    // --- Pre-classified binary tile format ------------------------------------
    namespace {
        constexpr uint32_t kTileBlobMagic = 0x4C49544Du;  // "MTIL"

        // A POI reconstructed from a binary tile: the graph builder only ever calls
        // Data()/HasVisitorAccess(), so this trivially carries both (no need to rebuild
        // the original factory subtype).
        class TStoredPoi : public IPoi {
        public:
            TStoredPoi(TPoi data, bool visitorAccess)
                : Data_(std::move(data)), VisitorAccess_(visitorAccess) {}
            const TPoi& Data() const override { return Data_; }
            bool HasVisitorAccess() const override { return VisitorAccess_; }

        private:
            TPoi Data_;
            bool VisitorAccess_;
        };

        struct TWriter {
            std::string Out;
            template <typename T>
            void Pod(const T& v) {
                Out.append(reinterpret_cast<const char*>(&v), sizeof(T));
            }
            void Str(const std::string& s) {
                Pod(static_cast<uint32_t>(s.size()));
                Out.append(s);
            }
            void Geom(const std::vector<TGeoPoint>& g) {
                Pod(static_cast<uint32_t>(g.size()));
                for (const TGeoPoint& p : g) {
                    Pod(p.Lat);
                    Pod(p.Lon);
                }
            }
            void Poi(const TPoi& p) {
                Pod(p.Location.Lat);
                Pod(p.Location.Lon);
                Pod(static_cast<uint8_t>(p.Kind));
                Pod(static_cast<uint8_t>(p.OnWikipedia));
                Pod(static_cast<uint8_t>(p.IsHeritage));
                Pod(static_cast<int32_t>(p.NearbyCategories));
                Pod(static_cast<int32_t>(p.NearbyPoints));
                Pod(static_cast<uint8_t>(p.OverrideBonus.has_value()));
                Pod(p.OverrideBonus.value_or(0.0));
                Str(p.Name);
                Str(p.Subtype);
                Str(p.Description);
                Str(p.Link);
                Str(p.WikipediaUrl);
                Str(p.PhotoUrl);
            }
        };

        // Bounds-checked reader; throws on truncation so a corrupt blob is rejected
        // wholesale rather than partially applied.
        struct TReader {
            const char* P;
            size_t Left;
            template <typename T>
            T Pod() {
                if (Left < sizeof(T)) {
                    throw std::runtime_error("tile blob truncated");
                }
                T v;
                std::memcpy(&v, P, sizeof(T));
                P += sizeof(T);
                Left -= sizeof(T);
                return v;
            }
            std::string Str() {
                const uint32_t n = Pod<uint32_t>();
                if (Left < n) {
                    throw std::runtime_error("tile blob truncated");
                }
                std::string s(P, n);
                P += n;
                Left -= n;
                return s;
            }
            std::vector<TGeoPoint> Geom() {
                const uint32_t n = Pod<uint32_t>();
                std::vector<TGeoPoint> g;
                g.reserve(n);
                for (uint32_t i = 0; i < n; ++i) {
                    const double lat = Pod<double>();
                    const double lon = Pod<double>();
                    g.push_back(TGeoPoint{lat, lon});
                }
                return g;
            }
            TPoi Poi() {
                TPoi p;
                p.Location.Lat = Pod<double>();
                p.Location.Lon = Pod<double>();
                p.Kind = static_cast<EPoiKind>(Pod<uint8_t>());
                p.OnWikipedia = Pod<uint8_t>() != 0;
                p.IsHeritage = Pod<uint8_t>() != 0;
                p.NearbyCategories = Pod<int32_t>();
                p.NearbyPoints = Pod<int32_t>();
                const bool hasOverride = Pod<uint8_t>() != 0;
                const double override = Pod<double>();
                if (hasOverride) {
                    p.OverrideBonus = override;
                }
                p.Name = Str();
                p.Subtype = Str();
                p.Description = Str();
                p.Link = Str();
                p.WikipediaUrl = Str();
                p.PhotoUrl = Str();
                return p;
            }
        };
    } // namespace

    std::string TOsmParser::SerializeState() const {
        TWriter w;
        w.Pod(kTileBlobMagic);
        w.Pod(static_cast<uint32_t>(Highways.size()));
        for (const THighway& h : Highways) {
            w.Pod(static_cast<uint8_t>(h.Kind));
            w.Geom(h.Geometry);
        }
        w.Geom(WaterVertices);
        w.Pod(static_cast<uint32_t>(ParkRings.size()));
        for (const TPolygon& r : ParkRings) {
            w.Pod(static_cast<uint8_t>(r.IsForest));
            w.Geom(r.Ring);
        }
        w.Pod(static_cast<uint32_t>(Pois.size()));
        for (const auto& poi : Pois) {
            w.Pod(static_cast<uint8_t>(poi->HasVisitorAccess()));
            w.Poi(poi->Data());
        }
        w.Pod(static_cast<uint32_t>(Amenities.size()));
        for (const TPoi& a : Amenities) {
            w.Poi(a);
        }
        return std::move(w.Out);
    }

    void TOsmParser::AddBinaryTile(std::string_view blob) {
        if (blob.size() < sizeof(uint32_t)) {
            return;  // absent / empty tile
        }
        try {
            TReader r{blob.data(), blob.size()};
            if (r.Pod<uint32_t>() != kTileBlobMagic) {
                return;  // not our format (e.g. a stray JSON blob)
            }
            // Parse into locals first, then commit — a truncated blob touches nothing.
            std::vector<THighway> highways;
            const uint32_t nH = r.Pod<uint32_t>();
            highways.reserve(nH);
            for (uint32_t i = 0; i < nH; ++i) {
                const auto kind = static_cast<EWayKind>(r.Pod<uint8_t>());
                highways.push_back(THighway{kind, r.Geom()});
            }
            std::vector<TGeoPoint> water = r.Geom();
            std::vector<TPolygon> parks;
            const uint32_t nP = r.Pod<uint32_t>();
            parks.reserve(nP);
            for (uint32_t i = 0; i < nP; ++i) {
                const bool isForest = r.Pod<uint8_t>() != 0;
                std::vector<TGeoPoint> ring = r.Geom();
                TBoundingBox bounds = BoundsOf(ring);
                parks.push_back(TPolygon{std::move(ring), bounds, isForest});
            }
            std::vector<std::unique_ptr<IPoi>> pois;
            const uint32_t nPoi = r.Pod<uint32_t>();
            pois.reserve(nPoi);
            for (uint32_t i = 0; i < nPoi; ++i) {
                const bool visitorAccess = r.Pod<uint8_t>() != 0;
                pois.push_back(std::make_unique<TStoredPoi>(r.Poi(), visitorAccess));
            }
            std::vector<TPoi> amenities;
            const uint32_t nA = r.Pod<uint32_t>();
            amenities.reserve(nA);
            for (uint32_t i = 0; i < nA; ++i) {
                amenities.push_back(r.Poi());
            }
            // Commit (append to the accumulating state, preserving per-tile order).
            for (THighway& h : highways) {
                Highways.push_back(std::move(h));
            }
            WaterVertices.insert(WaterVertices.end(), water.begin(), water.end());
            for (TPolygon& p : parks) {
                ParkRings.push_back(std::move(p));
            }
            for (auto& p : pois) {
                Pois.push_back(std::move(p));
            }
            for (TPoi& a : amenities) {
                Amenities.push_back(std::move(a));
            }
        } catch (const std::exception& e) {
            spdlog::warn("osm_parser: corrupt binary tile ignored: {}", e.what());
        }
    }
} // namespace NMoses
