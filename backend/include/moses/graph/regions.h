#pragma once

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "moses/util/geo.h"
#include "moses/util/http_client.h"

namespace NMoses {
    // One downloadable OSM extract resolved from the Geofabrik index.
    struct TRegion {
        std::string Name;  // Geofabrik id, e.g. "rhone-alpes" (used for the cache filename)
        std::string Url;   // .osm.pbf download URL
    };

    // Planet-wide region resolver backed by Geofabrik's machine-readable index
    // (https://download.geofabrik.de/index-v1.json): every extract on the server with
    // its coverage polygon and download URL. There is NO hardcoded list — any point on
    // Earth resolves to the *smallest* extract that covers it (so we download the least
    // data), or to nothing (oceans / unmapped). The index (~4 MB) is downloaded once
    // and cached on disk; afterwards resolution is fully offline.
    class TRegionIndex {
    public:
        // Load from `<cacheDir>/geofabrik-index-v1.json` if present, else download it
        // via `http` and cache it. On any failure the index is empty (no coverage).
        TRegionIndex(IHttpClient& http, const std::string& cacheDir);
        // Build directly from a parsed index document (tests / offline).
        explicit TRegionIndex(const nlohmann::json& indexJson);

        bool Loaded() const { return !Regions.empty(); }
        size_t Size() const { return Regions.size(); }

        // Smallest extract whose coverage contains the point; nullptr if none.
        const TRegion* RegionForPoint(const TGeoPoint& point) const;
        const TRegion* RegionForTile(const TTile& tile, double tileSizeDeg) const;

        // Every tile whose centre lies inside the named region's coverage polygon.
        // Empty if the name is unknown. Used to pre-generate a whole region's tiles
        // ahead of time (offline prep). Matched by exact Geofabrik id (e.g.
        // "ile-de-france", "france").
        std::vector<TTile> TilesCovering(const std::string& regionName, double tileSizeDeg) const;

    private:
        struct TEntry {
            TRegion Region;
            TBoundingBox Bounds;
            double Area = 0.0;  // total polygon area (deg^2), for smallest-first order
            // MultiPolygon: a list of polygons; each polygon is an exterior ring
            // followed by zero or more hole rings.
            std::vector<std::vector<std::vector<TGeoPoint>>> Polygons;
            bool Contains(const TGeoPoint& point) const;
        };
        std::vector<TEntry> Regions;  // sorted by Area ascending (smallest first)

        void Parse(const nlohmann::json& indexJson);
    };

    // Process-wide index, lazily loaded once per cache directory (the first caller
    // provides the http client + cache dir; later callers reuse the parsed index).
    const TRegionIndex& GetRegionIndex(IHttpClient& http, const std::string& cacheDir);
} // namespace NMoses
