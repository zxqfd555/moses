#include "moses/graph/regions.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>

#include <spdlog/spdlog.h>

namespace NMoses {
    namespace {
        constexpr const char* INDEX_URL = "https://download.geofabrik.de/index-v1.json";

        // Standard ray-casting point-in-ring test (lon = x, lat = y).
        bool PointInRing(const TGeoPoint& p, const std::vector<TGeoPoint>& ring) {
            bool inside = false;
            const double x = p.Lon;
            const double y = p.Lat;
            for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
                const double xi = ring[i].Lon, yi = ring[i].Lat;
                const double xj = ring[j].Lon, yj = ring[j].Lat;
                if (((yi > y) != (yj > y)) && (x < (xj - xi) * (y - yi) / (yj - yi) + xi)) {
                    inside = !inside;
                }
            }
            return inside;
        }

        // Shoelace area of a ring in deg^2 (sign-agnostic; only used for ordering).
        double RingArea(const std::vector<TGeoPoint>& ring) {
            double sum = 0.0;
            for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
                sum += (ring[j].Lon + ring[i].Lon) * (ring[j].Lat - ring[i].Lat);
            }
            return std::fabs(sum) * 0.5;
        }

        nlohmann::json ReadJsonFile(const std::string& path) {
            std::ifstream in(path);
            if (!in) {
                return nlohmann::json();
            }
            try {
                nlohmann::json j;
                in >> j;
                return j;
            } catch (const std::exception& e) {
                spdlog::warn("regions: failed to parse {}: {}", path, e.what());
                return nlohmann::json();
            }
        }
    } // namespace

    bool TRegionIndex::TEntry::Contains(const TGeoPoint& point) const {
        for (const auto& polygon : Polygons) {
            if (polygon.empty() || !PointInRing(point, polygon[0])) {
                continue;  // not inside this polygon's exterior ring
            }
            bool inHole = false;
            for (size_t k = 1; k < polygon.size(); ++k) {
                if (PointInRing(point, polygon[k])) {
                    inHole = true;
                    break;
                }
            }
            if (!inHole) {
                return true;
            }
        }
        return false;
    }

    void TRegionIndex::Parse(const nlohmann::json& root) {
        auto featuresIt = root.find("features");
        if (featuresIt == root.end() || !featuresIt->is_array()) {
            return;
        }
        for (const auto& feature : *featuresIt) {
            const auto& props = feature.value("properties", nlohmann::json::object());
            const std::string id = props.value("id", "");
            std::string pbf;
            if (auto urls = props.find("urls"); urls != props.end() && urls->is_object()) {
                pbf = urls->value("pbf", "");
            }
            if (id.empty() || pbf.empty()) {
                continue;
            }
            auto geomIt = feature.find("geometry");
            if (geomIt == feature.end() || !geomIt->is_object()) {
                continue;
            }
            const std::string type = geomIt->value("type", "");
            const auto coordsIt = geomIt->find("coordinates");
            if (coordsIt == geomIt->end() || !coordsIt->is_array()) {
                continue;
            }

            TEntry entry;
            entry.Region.Name = id;
            entry.Region.Url = pbf;

            // Turn one GeoJSON polygon ([ring, hole, ...]) into our ring list.
            auto addPolygon = [&](const nlohmann::json& poly) {
                std::vector<std::vector<TGeoPoint>> rings;
                for (const auto& ring : poly) {
                    std::vector<TGeoPoint> pts;
                    pts.reserve(ring.size());
                    for (const auto& c : ring) {
                        if (c.is_array() && c.size() >= 2) {
                            pts.push_back(TGeoPoint{c[1].get<double>(), c[0].get<double>()});
                        }
                    }
                    if (pts.size() >= 3) {
                        rings.push_back(std::move(pts));
                    }
                }
                if (!rings.empty()) {
                    entry.Polygons.push_back(std::move(rings));
                }
            };
            if (type == "Polygon") {
                addPolygon(*coordsIt);
            } else if (type == "MultiPolygon") {
                for (const auto& poly : *coordsIt) {
                    addPolygon(poly);
                }
            } else {
                continue;
            }
            if (entry.Polygons.empty()) {
                continue;
            }

            // Bounding box + total exterior area, used to rank smallest-first.
            bool first = true;
            for (const auto& polygon : entry.Polygons) {
                entry.Area += RingArea(polygon[0]);
                for (const TGeoPoint& v : polygon[0]) {
                    if (first) {
                        entry.Bounds = {v.Lat, v.Lon, v.Lat, v.Lon};
                        first = false;
                    } else {
                        entry.Bounds.Include(v);
                    }
                }
            }
            Regions.push_back(std::move(entry));
        }

        // Smallest extract first, so RegionForPoint returns the most specific match.
        std::sort(Regions.begin(), Regions.end(),
                  [](const TEntry& a, const TEntry& b) { return a.Area < b.Area; });
        spdlog::info("regions: loaded {} Geofabrik extracts from index", Regions.size());
    }

    TRegionIndex::TRegionIndex(const nlohmann::json& indexJson) {
        Parse(indexJson);
    }

    TRegionIndex::TRegionIndex(IHttpClient& http, const std::string& cacheDir) {
        const std::string path = cacheDir + "/geofabrik-index-v1.json";
        if (!std::filesystem::exists(path)) {
            try {
                std::filesystem::create_directories(cacheDir);
            } catch (const std::exception& e) {
                spdlog::error("regions: cannot create cache dir {}: {}", cacheDir, e.what());
            }
            spdlog::info("regions: downloading Geofabrik index (one-time): {}", INDEX_URL);
            if (!http.Download(INDEX_URL, path)) {
                spdlog::error("regions: failed to download {} — no map coverage available",
                              INDEX_URL);
                return;
            }
        }
        const nlohmann::json root = ReadJsonFile(path);
        if (root.is_null()) {
            // A corrupt cache file: drop it so the next run re-downloads.
            std::error_code ec;
            std::filesystem::remove(path, ec);
            return;
        }
        Parse(root);
    }

    const TRegion* TRegionIndex::RegionForPoint(const TGeoPoint& point) const {
        // Regions are sorted smallest-first, so the first containing one is the most
        // specific (least data to download).
        for (const TEntry& entry : Regions) {
            if (entry.Bounds.Contains(point) && entry.Contains(point)) {
                return &entry.Region;
            }
        }
        return nullptr;
    }

    const TRegion* TRegionIndex::RegionForTile(const TTile& tile, double tileSizeDeg) const {
        const TBoundingBox b = TileBounds(tile, tileSizeDeg);
        return RegionForPoint(TGeoPoint{(b.MinLat + b.MaxLat) / 2.0, (b.MinLon + b.MaxLon) / 2.0});
    }

    std::vector<TTile> TRegionIndex::TilesCovering(const std::string& regionName,
                                                   double tileSizeDeg) const {
        std::vector<TTile> tiles;
        const TEntry* match = nullptr;
        for (const TEntry& entry : Regions) {
            if (entry.Region.Name == regionName) {
                match = &entry;
                break;
            }
        }
        if (!match) {
            return tiles;
        }
        // Walk the region's bounding-box grid, keeping a tile if it OVERLAPS the
        // (multi)polygon — tested by its centre or any of its four corners. Centre-only
        // would drop boundary tiles whose centre sits just outside the polygon while
        // they still hold real data (Geofabrik extracts buffer past the polygon), which
        // a search near the region edge needs. Fully-outside tiles (sea/foreign) are
        // still skipped, so we don't bloat the pack.
        for (const TTile& tile : TilesForBox(match->Bounds, tileSizeDeg)) {
            const TBoundingBox b = TileBounds(tile, tileSizeDeg);
            const TGeoPoint probes[5] = {
                {(b.MinLat + b.MaxLat) / 2.0, (b.MinLon + b.MaxLon) / 2.0},  // centre
                {b.MinLat, b.MinLon}, {b.MinLat, b.MaxLon},
                {b.MaxLat, b.MinLon}, {b.MaxLat, b.MaxLon},                  // corners
            };
            bool overlaps = false;
            for (const TGeoPoint& p : probes) {
                if (match->Contains(p)) {
                    overlaps = true;
                    break;
                }
            }
            if (overlaps) {
                tiles.push_back(tile);
            }
        }
        return tiles;
    }

    const TRegionIndex& GetRegionIndex(IHttpClient& http, const std::string& cacheDir) {
        // One parsed index per cache directory (shared in production, isolated per
        // temp dir in tests). Guarded so concurrent worker threads load it once.
        static std::mutex mutex;
        static std::map<std::string, std::unique_ptr<TRegionIndex>> cache;
        std::lock_guard<std::mutex> lock(mutex);
        auto it = cache.find(cacheDir);
        if (it == cache.end()) {
            it = cache.emplace(cacheDir, std::make_unique<TRegionIndex>(http, cacheDir)).first;
        }
        return *it->second;
    }
} // namespace NMoses
