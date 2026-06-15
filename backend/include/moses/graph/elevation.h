#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "moses/formats/route.h"
#include "moses/util/geo.h"
#include "moses/util/http_client.h"

namespace NMoses {
    // Best-effort elevation lookup against a public DEM API (open-elevation).
    // OSM nodes rarely carry elevation, so we query it only for the handful of
    // FINAL routes — never inside the search. Results are cached to disk (keyed by
    // rounded coordinate) and reused across runs. Any failure degrades gracefully
    // to "no elevation" rather than aborting the search.
    class TElevation {
    public:
        TElevation(IHttpClient& http, std::string cachePath,
                   std::string endpoint = "https://api.open-elevation.com/api/v1/lookup");

        // Elevation in meters for each point (NaN where unknown). Fills the cache.
        std::vector<double> Lookup(const std::vector<TGeoPoint>& points);

        // Downsample a route's polyline, look up elevations, and fill its
        // ElevationGainMeters / ElevationLossMeters (total ascent / descent).
        void FillRouteElevation(TRoute& route, size_t maxSamples = 120);

        // Persist the in-memory cache to disk (called after a batch of lookups).
        void Save() const;

    private:
        IHttpClient& Http;
        std::string CachePath;
        std::string Endpoint;
        std::unordered_map<int64_t, double> Cache;  // rounded-coord key -> elevation

        static int64_t Key(const TGeoPoint& p);
        void Load();
    };
} // namespace NMoses
