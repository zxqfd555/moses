#include "moses/graph/regions.h"

namespace NMoses {
    namespace {
        // base = "https://download.geofabrik.de/europe/france/"
        TRegion MakeRegion(std::string name, std::string slug, TBoundingBox bounds) {
            return TRegion{std::move(name),
                           "https://download.geofabrik.de/europe/france/" + slug + "-latest.osm.pbf",
                           bounds};
        }
    } // namespace

    const std::vector<TRegion>& KnownRegions() {
        // Île-de-France first so tiles in the Paris area always resolve to it.
        // Bounds are deliberately generous (Geofabrik extracts spill past the admin
        // boundary anyway). Add regions here to widen coverage — no code changes
        // elsewhere are needed.
        static const std::vector<TRegion> regions = {
            MakeRegion("ile-de-france", "ile-de-france", {48.10, 1.40, 49.25, 3.60}),
            MakeRegion("picardie", "picardie", {48.80, 1.30, 50.40, 4.30}),
            MakeRegion("haute-normandie", "haute-normandie", {48.60, -0.10, 50.10, 1.85}),
            MakeRegion("centre", "centre", {46.30, 0.05, 48.95, 3.10}),
            MakeRegion("champagne-ardenne", "champagne-ardenne", {47.55, 3.30, 50.20, 5.95}),
            MakeRegion("bourgogne", "bourgogne", {46.15, 2.80, 48.45, 5.55}),
        };
        return regions;
    }

    const TRegion* RegionForTile(const TTile& tile, double tileSizeDeg) {
        const TBoundingBox b = TileBounds(tile, tileSizeDeg);
        const TGeoPoint center{(b.MinLat + b.MaxLat) / 2.0, (b.MinLon + b.MaxLon) / 2.0};
        for (const TRegion& region : KnownRegions()) {
            if (region.Bounds.Contains(center)) {
                return &region;
            }
        }
        return nullptr;
    }
} // namespace NMoses
