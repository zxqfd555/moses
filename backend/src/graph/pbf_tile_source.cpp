#include "moses/graph/pbf_tile_source.h"

#include <cstdint>
#include <fstream>
#include <filesystem>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

// libosmium (header-only, fetched at configure time). PBF reading uses zlib +
// protozero, both provided by Conan.
#include <osmium/area/assembler.hpp>
#include <osmium/area/multipolygon_manager.hpp>
#include <osmium/handler.hpp>
#include <osmium/handler/node_locations_for_ways.hpp>
#include <osmium/index/map/flex_mem.hpp>
#include <osmium/io/pbf_input.hpp>
#include <osmium/relations/relations_manager.hpp>
#include <osmium/tags/tags_filter.hpp>
#include <osmium/visitor.hpp>

#include "moses/graph/regions.h"

namespace NMoses {
    namespace {
        // Per-tile cache version. Bump when TileFromPbf changes what it extracts;
        // re-tiling is local and cheap, so NO re-download is ever needed.
        // v2: also extracts forest/park multipolygon RELATIONS (not just closed ways).
        constexpr int PBF_TILE_VERSION = 2;

        int64_t TileKey(const TTile& tile) {
            return (static_cast<int64_t>(tile.X) << 32) ^ static_cast<uint32_t>(tile.Y);
        }

        nlohmann::json EmptyTile() {
            return nlohmann::json{{"elements", nlohmann::json::array()}};
        }

        // We keep a node/way only if it carries a tag family the parser uses.
        bool RelevantNode(const osmium::TagList& tags) {
            return tags.has_key("tourism") || tags.has_key("historic") || tags.has_key("amenity") ||
                   tags.has_key("natural") || tags.has_key("man_made") || tags.has_key("leisure");
        }
        bool RelevantWay(const osmium::TagList& tags) {
            return tags.has_key("highway") || tags.has_key("waterway") || tags.has_key("natural") ||
                   tags.has_key("leisure") || tags.has_key("landuse") || tags.has_key("tourism") ||
                   tags.has_key("historic") || tags.has_key("amenity") || tags.has_key("man_made") ||
                   tags.has_key("building");
        }

        nlohmann::json TagsToJson(const osmium::TagList& tags) {
            nlohmann::json j = nlohmann::json::object();
            for (const osmium::Tag& tag : tags) {
                j[tag.key()] = tag.value();
            }
            return j;
        }

        // Emit one Overpass-shaped "way" (full geometry, once) into the tile that owns
        // its first vertex. Shared by raw ways and by assembled multipolygon rings, so
        // both reach the parser the same way. No-op if no vertex lands in a needed tile.
        void EmitWay(std::unordered_map<int64_t, nlohmann::json>& buckets,
                     const std::unordered_set<int64_t>& needed, double tileSize,
                     const nlohmann::json& tags, const std::vector<TGeoPoint>& geom) {
            nlohmann::json geometry = nlohmann::json::array();
            int64_t ownerKey = 0;
            bool haveOwner = false;
            for (const TGeoPoint& p : geom) {
                geometry.push_back({{"lat", p.Lat}, {"lon", p.Lon}});
                if (!haveOwner) {
                    const int64_t key = TileKey(TileOf(p, tileSize));
                    if (needed.count(key) != 0) {
                        ownerKey = key;
                        haveOwner = true;
                    }
                }
            }
            if (!haveOwner || geometry.empty()) {
                return;
            }
            buckets[ownerKey].push_back(
                {{"type", "way"}, {"tags", tags}, {"geometry", std::move(geometry)}});
        }
    } // namespace

    TPbfTileSource::TPbfTileSource(IHttpClient& http, std::string cacheDir, double tileSizeDeg)
        : Http(http)
        , CacheDir(std::move(cacheDir))
        , TileSizeDeg(tileSizeDeg)
        , Regions(GetRegionIndex(http, CacheDir))
    {
    }

    std::string TPbfTileSource::TileCachePath(const TTile& tile) const {
        std::ostringstream os;
        os << CacheDir << "/pbf" << static_cast<int>(TileSizeDeg * 1000) << "v" << PBF_TILE_VERSION
           << "_" << tile.X << "_" << tile.Y << ".json";
        return os.str();
    }

    std::string TPbfTileSource::ExtractPath(const std::string& regionName) const {
        return CacheDir + "/extracts/" + regionName + ".osm.pbf";
    }

    bool TPbfTileSource::IsCached(const TTile& tile) const {
        return std::filesystem::exists(TileCachePath(tile));
    }

    bool TPbfTileSource::IsExtractPresent(const std::string& regionName) const {
        return std::filesystem::exists(ExtractPath(regionName));
    }

    nlohmann::json TPbfTileSource::FetchTile(const TTile& tile) {
        const std::string path = TileCachePath(tile);
        if (!std::filesystem::exists(path)) {
            return EmptyTile();
        }
        try {
            std::ifstream in(path);
            nlohmann::json j;
            in >> j;
            return j;
        } catch (const std::exception& e) {
            spdlog::warn("pbf: corrupt tile cache {}: {}", path, e.what());
            return EmptyTile();
        }
    }

    std::string TPbfTileSource::EnsureExtract(const std::string& regionName, const std::string& url) {
        const std::string path = ExtractPath(regionName);
        if (std::filesystem::exists(path)) {
            return path;
        }
        try {
            std::filesystem::create_directories(std::filesystem::path(path).parent_path());
        } catch (const std::exception& e) {
            spdlog::error("pbf: cannot create extract dir: {}", e.what());
            return "";
        }
        spdlog::info("pbf: downloading region '{}' extract (one-time): {}", regionName, url);
        // Download to a temp file, then rename, so an interrupted download does not
        // leave a half-file that looks complete.
        const std::string tmp = path + ".part";
        // Adapt our (region, now, total) progress hook to the http client's byte hook.
        TDownloadProgress httpProgress;
        if (DownloadProgress) {
            httpProgress = [this, &regionName](int64_t now, int64_t total) {
                DownloadProgress(regionName, now, total);
            };
        }
        if (!Http.Download(url, tmp, httpProgress)) {
            spdlog::error("pbf: failed to download {}", url);
            std::filesystem::remove(tmp);
            return "";
        }
        std::error_code ec;
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            spdlog::error("pbf: cannot finalise extract {}: {}", path, ec.message());
            return "";
        }
        spdlog::info("pbf: region '{}' extract ready", regionName);
        return path;
    }

    void TPbfTileSource::TileFromPbf(const std::string& pbfPath, const std::vector<TTile>& neededTiles,
                                     const TProgress& progress, size_t& done, size_t total) {
        std::unordered_set<int64_t> neededSet;
        neededSet.reserve(neededTiles.size() * 2);
        for (const TTile& t : neededTiles) {
            neededSet.insert(TileKey(t));
        }

        // Accumulate Overpass-shaped elements per needed tile.
        std::unordered_map<int64_t, nlohmann::json> buckets;

        const double tileSize = TileSizeDeg;

        struct THandler : osmium::handler::Handler {
            std::unordered_set<int64_t>* Needed;
            std::unordered_map<int64_t, nlohmann::json>* Buckets;
            double TileSize;

            void node(const osmium::Node& n) {
                if (!n.location().valid() || !RelevantNode(n.tags())) {
                    return;
                }
                const TGeoPoint loc{n.location().lat(), n.location().lon()};
                const int64_t key = TileKey(TileOf(loc, TileSize));
                if (!Needed->count(key)) {
                    return;
                }
                nlohmann::json el{{"type", "node"}, {"lat", loc.Lat}, {"lon", loc.Lon},
                                  {"tags", TagsToJson(n.tags())}};
                (*Buckets)[key].push_back(std::move(el));
            }

            void way(const osmium::Way& w) {
                if (!RelevantWay(w.tags())) {
                    return;
                }
                // Owning tile = first node in a needed tile (set inside EmitWay); the
                // whole geometry is emitted once and reconstructed when all tiles load.
                std::vector<TGeoPoint> geom;
                geom.reserve(w.nodes().size());
                for (const auto& nodeRef : w.nodes()) {
                    if (nodeRef.location().valid()) {
                        geom.push_back({nodeRef.location().lat(), nodeRef.location().lon()});
                    }
                }
                EmitWay(*Buckets, *Needed, TileSize, TagsToJson(w.tags()), geom);
            }
        };

        THandler handler;
        handler.Needed = &neededSet;
        handler.Buckets = &buckets;
        handler.TileSize = tileSize;

        try {
            using TIndex =
                osmium::index::map::FlexMem<osmium::unsigned_object_id_type, osmium::Location>;

            // --- Pass 1: collect forest/park multipolygon RELATIONS. Big woods/parks
            // (with clearings) are mapped as relations, not closed ways; we assemble
            // them so paths inside them get the forest/park bonus too. This COMPLEMENTS
            // the raw-way handling below — way polygons still flow through THandler. ---
            osmium::TagsFilter areaFilter{false};
            areaFilter.add_rule(true, "landuse", "forest");
            areaFilter.add_rule(true, "natural", "wood");
            areaFilter.add_rule(true, "leisure", "park");
            areaFilter.add_rule(true, "leisure", "nature_reserve");
            areaFilter.add_rule(true, "leisure", "garden");
            areaFilter.add_rule(true, "landuse", "recreation_ground");
            areaFilter.add_rule(true, "landuse", "meadow");
            const osmium::area::Assembler::config_type assemblerConfig;
            osmium::area::MultipolygonManager<osmium::area::Assembler> mpManager{assemblerConfig,
                                                                                 areaFilter};
            osmium::relations::read_relations(osmium::io::File{pbfPath}, mpManager);

            // --- Pass 2: nodes + ways. Location handler fills coordinates; `handler`
            // emits node/way elements; the manager assembles the collected relations
            // and we emit each assembled multipolygon's outer rings as synthetic
            // forest/park "ways" into the same tile buckets. ---
            TIndex index;
            osmium::handler::NodeLocationsForWays<TIndex> locationHandler{index};
            locationHandler.ignore_errors();  // tolerate ways referencing nodes outside the extract

            osmium::io::Reader reader{pbfPath, osmium::osm_entity_bits::node | osmium::osm_entity_bits::way};
            osmium::apply(
                reader, locationHandler, handler,
                mpManager.handler([&](osmium::memory::Buffer&& areaBuffer) {
                    for (const osmium::Area& area : areaBuffer.select<osmium::Area>()) {
                        if (area.from_way()) {
                            continue;  // closed-way areas already handled by THandler::way
                        }
                        const nlohmann::json tags = TagsToJson(area.tags());
                        for (const auto& ring : area.outer_rings()) {
                            std::vector<TGeoPoint> geom;
                            for (const auto& nr : ring) {
                                if (nr.location().valid()) {
                                    geom.push_back({nr.location().lat(), nr.location().lon()});
                                }
                            }
                            EmitWay(buckets, neededSet, tileSize, tags, geom);
                        }
                    }
                }));
            reader.close();
        } catch (const std::exception& e) {
            spdlog::error("pbf: failed to read {}: {}", pbfPath, e.what());
            // Fall through: still write empty tiles so we don't loop forever.
        }

        // Persist every needed tile (even empty ones) so they count as prepared.
        for (const TTile& tile : neededTiles) {
            nlohmann::json doc;
            auto it = buckets.find(TileKey(tile));
            doc["elements"] = (it != buckets.end()) ? it->second : nlohmann::json::array();
            try {
                std::ofstream out(TileCachePath(tile));
                out << doc.dump();
            } catch (const std::exception& e) {
                spdlog::warn("pbf: cannot write tile cache: {}", e.what());
            }
            if (progress) {
                progress(++done, total);
            }
        }
    }

    void TPbfTileSource::PrepareTiles(const std::vector<TTile>& tiles, const TProgress& progress) {
        try {
            std::filesystem::create_directories(CacheDir);
        } catch (const std::exception& e) {
            spdlog::error("pbf: cannot create cache dir {}: {}", CacheDir, e.what());
            return;
        }

        // Only work on tiles we don't already have.
        std::vector<TTile> missing;
        for (const TTile& tile : tiles) {
            if (!IsCached(tile)) {
                missing.push_back(tile);
            }
        }
        if (missing.empty()) {
            if (progress) {
                progress(tiles.size(), tiles.size());
            }
            return;
        }

        // Group missing tiles by the region that owns them.
        std::unordered_map<std::string, std::vector<TTile>> byRegion;
        std::unordered_map<std::string, std::string> regionUrl;
        std::vector<TTile> orphanTiles;  // no known region
        for (const TTile& tile : missing) {
            const TRegion* region = Regions.RegionForTile(tile, TileSizeDeg);
            if (!region) {
                orphanTiles.push_back(tile);
                continue;
            }
            byRegion[region->Name].push_back(tile);
            regionUrl[region->Name] = region->Url;
        }
        if (!orphanTiles.empty()) {
            spdlog::warn("pbf: {} tile(s) lie outside all known regions; add them in regions.cpp",
                         orphanTiles.size());
        }

        size_t done = 0;
        const size_t total = missing.size();

        for (auto& [name, regionTiles] : byRegion) {
            const std::string pbfPath = EnsureExtract(name, regionUrl[name]);
            if (pbfPath.empty()) {
                // Download failed. Do NOT cache empty tiles: the failure is usually
                // transient, and a persisted empty would silently block every retry
                // (the search just reports "no data" instead). FetchTile returns an
                // empty tile for the missing file, so this search still finishes.
                if (progress) {
                    done += regionTiles.size();
                    progress(done, total);
                }
                continue;
            }
            TileFromPbf(pbfPath, regionTiles, progress, done, total);
        }

        // Orphan tiles (outside every known region) are NOT cached. Caching them as
        // empty would shadow the area forever — if a region covering it is added
        // later, the stale empty tile would hide it and no download would trigger.
        // The RegionForTile lookup is cheap, so re-checking each run costs nothing.
        if (progress && !orphanTiles.empty()) {
            done += orphanTiles.size();
            progress(done, total);
        }
    }
} // namespace NMoses
