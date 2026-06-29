#include "moses/graph/pbf_tile_source.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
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

#include "moses/graph/osm_parser.h"
#include "moses/graph/regions.h"

namespace NMoses {
    namespace {
        // Per-tile cache version. Bump when TileFromPbf changes what it extracts;
        // re-tiling is local and cheap, so NO re-download is ever needed.
        // v2: also extracts forest/park multipolygon RELATIONS (not just closed ways).
        // v3: self-contained — every way emitted into ALL tiles it touches, so a pre-baked
        //     pack/tile is complete at search-zone edges (routes bit-identical to a fresh
        //     per-footprint tiling). The graph builder dedups the duplicate boundary edges.
        //     The per-search graph build (the real cost) was made ~3x faster separately
        //     (ring spatial index + edge-centric POI attach in osm_parser/graph.cpp).
        // v6: the PACK stores PRE-CLASSIFIED BINARY tiles (TOsmParser::SerializeState),
        //     not JSON — a search deserializes typed records, skipping JSON parse AND tag
        //     re-classification (was ~67% of req->resp on dense Paris). Per-file cache
        //     stays JSON. Same self-contained tiling as v3, so routes are unchanged.
        constexpr int PBF_TILE_VERSION = 6;

        // Version stamp for a packed tile: folds the tile-cache version AND the tile
        // size, so a pack built at one size never serves stale slices at another.
        int PackVersion(double tileSizeDeg) {
            return PBF_TILE_VERSION * 100000 + static_cast<int>(tileSizeDeg * 1000 + 0.5);
        }

        int64_t TileKey(const TTile& tile) {
            return (static_cast<int64_t>(tile.X) << 32) ^ static_cast<uint32_t>(tile.Y);
        }

        // How many tiles to hold in RAM per libosmium pass. A whole region in one pass
        // can need many GB (all its tiles' elements at once); persisting in batches
        // bounds memory at the cost of re-reading the extract once per batch. Normal
        // search zones are far smaller than this, so they stay one pass (unchanged).
        size_t PrepareBatchSize() {
            if (const char* v = std::getenv("MOSES_PREPARE_BATCH"); v && *v) {
                const long n = std::strtol(v, nullptr, 10);
                if (n > 0) {
                    return static_cast<size_t>(n);
                }
            }
            return 96;
        }

        // Cap on the size of an extract we will auto-download + tile (MB). libosmium
        // holds the WHOLE extract's node index in RAM, so tiling a giant parent extract
        // (france-latest 4.8 GB, britain-and-ireland 6 GB, europe 33 GB) — pulled in by a
        // coastal/border/overseas tile that no small sub-region covers — OOMs a small box
        // and wastes a multi-GB download. Applies at BOTH prep and search: a tile that
        // only a too-big extract covers is left empty (the route uses the land tiles that
        // ARE present). Every French région is < 600 MB, so this never blocks a real land
        // search; it only stops the catastrophic parent downloads. 0 disables the cap.
        constexpr int64_t kDefaultMaxExtractMb = 1500;
        int64_t PrepareMaxExtractMb() {
            if (const char* v = std::getenv("MOSES_PREPARE_MAX_EXTRACT_MB"); v && *v) {
                return static_cast<int64_t>(std::strtoll(v, nullptr, 10));  // 0 = unlimited
            }
            return kDefaultMaxExtractMb;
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

        // Self-contained tiling: emit a way WHOLE into EVERY tile (in `persist`) any of
        // its vertices falls into, so a search sees every way touching its loaded tiles
        // regardless of how the world was tiled (a pre-baked pack is complete at search-
        // zone edges). A boundary way then appears in two loaded tiles; the graph builder
        // dedups the duplicate edges. Batch-safe: each tile belongs to one batch, so a way
        // spanning batches is written into each batch's tiles independently.
        void EmitWayMultiTile(std::unordered_map<int64_t, nlohmann::json>& buckets,
                              const std::unordered_set<int64_t>& persist, double tileSize,
                              const nlohmann::json& tags, const std::vector<TGeoPoint>& geom) {
            nlohmann::json geometry = nlohmann::json::array();
            std::vector<int64_t> touched;  // distinct persist tiles this way enters
            for (const TGeoPoint& p : geom) {
                geometry.push_back({{"lat", p.Lat}, {"lon", p.Lon}});
                const int64_t key = TileKey(TileOf(p, tileSize));
                if (persist.count(key) != 0 &&
                    std::find(touched.begin(), touched.end(), key) == touched.end()) {
                    touched.push_back(key);
                }
            }
            if (geometry.empty() || touched.empty()) {
                return;
            }
            for (const int64_t key : touched) {
                buckets[key].push_back({{"type", "way"}, {"tags", tags}, {"geometry", geometry}});
            }
        }
    } // namespace

    TPbfTileSource::TPbfTileSource(IHttpClient& http, std::string cacheDir, double tileSizeDeg)
        : Http(http)
        , CacheDir(std::move(cacheDir))
        , TileSizeDeg(tileSizeDeg)
        , Regions(GetRegionIndex(http, CacheDir))
    {
        if (const char* packPath = std::getenv("MOSES_TILE_PACK"); packPath && *packPath) {
            Pack = GetTilePack(packPath);
        }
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
        if (Pack) {
            return Pack->Has(tile.X, tile.Y, PackVersion(TileSizeDeg));
        }
        return std::filesystem::exists(TileCachePath(tile));
    }

    bool TPbfTileSource::IsExtractPresent(const std::string& regionName) const {
        return std::filesystem::exists(ExtractPath(regionName));
    }

    nlohmann::json TPbfTileSource::FetchTile(const TTile& tile) {
        if (Pack) {
            const std::string bytes = Pack->Read(tile.X, tile.Y, PackVersion(TileSizeDeg));
            if (bytes.empty()) {
                return EmptyTile();  // absent, or stored empty
            }
            nlohmann::json j = nlohmann::json::parse(bytes, nullptr, false);
            return j.is_discarded() ? EmptyTile() : j;
        }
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

    std::optional<std::string> TPbfTileSource::FetchTileBinary(const TTile& tile) {
        if (!Pack) {
            return std::nullopt;  // per-file cache is JSON — caller uses FetchTile
        }
        // Pack blobs are the pre-classified binary tile (see TOsmParser::SerializeState).
        // "" means absent; AddBinaryTile treats it as an empty tile.
        return Pack->Read(tile.X, tile.Y, PackVersion(TileSizeDeg));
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

    void TPbfTileSource::TileFromPbf(const std::string& pbfPath,
                                     const std::vector<TTile>& persistTiles, const TProgress& progress,
                                     size_t& done, size_t total) {
        std::unordered_set<int64_t> persistSet;
        persistSet.reserve(persistTiles.size() * 2);
        for (const TTile& t : persistTiles) {
            persistSet.insert(TileKey(t));
        }

        // Accumulate Overpass-shaped elements per persisted tile (memory is bounded to
        // the current batch, not the whole region).
        std::unordered_map<int64_t, nlohmann::json> buckets;

        const double tileSize = TileSizeDeg;

        struct THandler : osmium::handler::Handler {
            std::unordered_set<int64_t>* Persist;
            std::unordered_map<int64_t, nlohmann::json>* Buckets;
            double TileSize;

            void node(const osmium::Node& n) {
                if (!n.location().valid() || !RelevantNode(n.tags())) {
                    return;
                }
                const TGeoPoint loc{n.location().lat(), n.location().lon()};
                const int64_t key = TileKey(TileOf(loc, TileSize));
                if (!Persist->count(key)) {
                    return;  // node's own tile isn't in this batch
                }
                nlohmann::json el{{"type", "node"}, {"lat", loc.Lat}, {"lon", loc.Lon},
                                  {"tags", TagsToJson(n.tags())}};
                (*Buckets)[key].push_back(std::move(el));
            }

            void way(const osmium::Way& w) {
                if (!RelevantWay(w.tags())) {
                    return;
                }
                std::vector<TGeoPoint> geom;
                geom.reserve(w.nodes().size());
                for (const auto& nodeRef : w.nodes()) {
                    if (nodeRef.location().valid()) {
                        geom.push_back({nodeRef.location().lat(), nodeRef.location().lon()});
                    }
                }
                EmitWayMultiTile(*Buckets, *Persist, TileSize, TagsToJson(w.tags()), geom);
            }
        };

        THandler handler;
        handler.Persist = &persistSet;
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
                            EmitWayMultiTile(buckets, persistSet, tileSize, tags, geom);
                        }
                    }
                }));
            reader.close();
        } catch (const std::exception& e) {
            spdlog::error("pbf: failed to read {}: {}", pbfPath, e.what());
            // Fall through: still write empty tiles so we don't loop forever.
        }

        // Persist every batch tile (even empty ones) so they count as prepared.
        for (const TTile& tile : persistTiles) {
            nlohmann::json doc;
            auto it = buckets.find(TileKey(tile));
            doc["elements"] = (it != buckets.end()) ? it->second : nlohmann::json::array();
            try {
                if (Pack) {
                    // Pre-classify the tile ONCE here (prep) and store the compact binary,
                    // so a search just deserializes typed records — no JSON parse, no tag
                    // re-classification (the dominant per-search cost on dense areas).
                    TOsmParser classifier;
                    classifier.AddOverpassJson(doc);
                    Pack->Append(tile.X, tile.Y, PackVersion(TileSizeDeg), classifier.SerializeState());
                } else {
                    std::ofstream out(TileCachePath(tile));
                    out << doc.dump();
                }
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

        const int64_t maxExtractMb = PrepareMaxExtractMb();
        for (auto& [name, regionTiles] : byRegion) {
            // Skip extracts above the prep cap (too big to tile in RAM here). Use the
            // on-disk size if already downloaded, else a cheap HEAD — so a giant extract
            // is never even downloaded.
            if (maxExtractMb > 0) {
                int64_t sizeMb = -1;
                const std::string existing = ExtractPath(name);
                if (std::filesystem::exists(existing)) {
                    std::error_code ec;
                    const auto bytes = std::filesystem::file_size(existing, ec);
                    if (!ec) {
                        sizeMb = static_cast<int64_t>(bytes / (1024 * 1024));
                    }
                } else {
                    const long long bytes = Http.ContentLength(regionUrl[name]);
                    if (bytes > 0) {
                        sizeMb = static_cast<int64_t>(bytes / (1024 * 1024));
                    }
                }
                if (sizeMb > maxExtractMb) {
                    spdlog::warn("pbf: skipping region '{}' ({} MB > {} MB cap): {} tile(s) not "
                                 "prepared (near a border; needs a smaller extract)",
                                 name, sizeMb, maxExtractMb, regionTiles.size());
                    done += regionTiles.size();
                    if (progress) {
                        progress(done, total);
                    }
                    continue;
                }
            }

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
            // Persist in batches to bound memory (ways are self-contained, so batching
            // does not change the result). One batch when the group is small.
            const size_t batchSize = PrepareBatchSize();
            for (size_t i = 0; i < regionTiles.size(); i += batchSize) {
                const std::vector<TTile> batch(
                    regionTiles.begin() + static_cast<std::ptrdiff_t>(i),
                    regionTiles.begin() +
                        static_cast<std::ptrdiff_t>(std::min(i + batchSize, regionTiles.size())));
                TileFromPbf(pbfPath, batch, progress, done, total);
            }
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

    size_t TPbfTileSource::PrepareRegion(const std::string& regionName, const TProgress& progress) {
        const std::vector<TTile> tiles = Regions.TilesCovering(regionName, TileSizeDeg);
        if (tiles.empty()) {
            spdlog::error("pbf: region '{}' has no coverage in the Geofabrik index", regionName);
            return 0;
        }
        spdlog::info("pbf: preparing {} tiles for region '{}' ({})", tiles.size(), regionName,
                     Pack ? "packed" : "per-file");
        PrepareTiles(tiles, progress);
        return tiles.size();
    }
} // namespace NMoses
