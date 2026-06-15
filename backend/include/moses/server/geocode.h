#pragma once

#include <mutex>
#include <string>
#include <unordered_map>

#include <nlohmann/json.hpp>

#include "moses/util/http_client.h"

namespace NMoses {
    // Autocomplete geocoder backed by the public Photon API. It turns a typed
    // query ("Saint Remy", "Лувр") into a small list of suggestions, each with a
    // label, a type (city / station / POI ...) and coordinates. Results are cached
    // in memory so repeated keystrokes do not hammer the upstream service.
    class TGeocoder {
    public:
        // The bias center nudges Photon to rank nearby results first. It defaults to
        // central Paris so the product's Île-de-France examples ("Saint Remy" ->
        // Saint-Rémy-lès-Chevreuse, "Лувр" -> Musée du Louvre) surface at the top.
        TGeocoder(IHttpClient& http, std::string endpoint = "https://photon.komoot.io/api",
                  double biasLat = 48.8566, double biasLon = 2.3522);

        // Returns a JSON array: [{ "label": ..., "type": ..., "lat": ..., "lon": ... }, ...].
        nlohmann::json Search(const std::string& query, const std::string& lang = "en",
                              int limit = 8);

    private:
        IHttpClient& Http;
        std::string Endpoint;
        double BiasLat;
        double BiasLon;

        std::mutex Mutex;
        std::unordered_map<std::string, nlohmann::json> Cache;  // "lang|query" -> result

        // Convert a Photon GeoJSON response into our compact suggestion array.
        static nlohmann::json ToSuggestions(const nlohmann::json& photon);
    };

    // Percent-encode a string for use in a URL query (exposed for testing).
    std::string UrlEncode(const std::string& value);
} // namespace NMoses
