#include "moses/server/geocode.h"

#include <cctype>
#include <iomanip>
#include <sstream>
#include <vector>

#include <spdlog/spdlog.h>

namespace NMoses {
    std::string UrlEncode(const std::string& value) {
        std::ostringstream out;
        out << std::hex << std::uppercase;
        for (unsigned char c : value) {
            // RFC 3986 unreserved characters pass through untouched.
            if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
                out << c;
            } else {
                out << '%' << std::setw(2) << std::setfill('0') << static_cast<int>(c);
            }
        }
        return out.str();
    }

    namespace {
        // Build a human-readable label from a Photon feature's properties.
        std::string BuildLabel(const nlohmann::json& props) {
            // Prefer the feature name, then add the most useful context available.
            std::string label = props.value("name", "");
            std::vector<std::string> context;
            for (const char* key : {"city", "state", "country"}) {
                const std::string v = props.value(key, "");
                if (!v.empty() && v != label) {
                    context.push_back(v);
                }
            }
            for (const std::string& c : context) {
                if (label.empty()) {
                    label = c;
                } else {
                    label += ", " + c;
                }
            }
            return label;
        }

        // A short type tag like "railway: station" or "tourism: museum".
        std::string BuildType(const nlohmann::json& props) {
            const std::string key = props.value("osm_key", "");
            const std::string value = props.value("osm_value", "");
            if (key.empty()) {
                return props.value("type", "place");
            }
            return value.empty() ? key : key + ": " + value;
        }
    } // namespace

    TGeocoder::TGeocoder(IHttpClient& http, std::string endpoint, double biasLat, double biasLon)
        : Http(http)
        , Endpoint(std::move(endpoint))
        , BiasLat(biasLat)
        , BiasLon(biasLon)
    {
    }

    nlohmann::json TGeocoder::ToSuggestions(const nlohmann::json& photon) {
        nlohmann::json out = nlohmann::json::array();
        auto featuresIt = photon.find("features");
        if (featuresIt == photon.end() || !featuresIt->is_array()) {
            return out;
        }
        for (const auto& feature : *featuresIt) {
            const auto& geom = feature.at("geometry");
            const auto& coords = geom.at("coordinates");  // [lon, lat]
            const auto& props = feature.value("properties", nlohmann::json::object());
            out.push_back({
                {"label", BuildLabel(props)},
                {"type", BuildType(props)},
                {"lat", coords.at(1).get<double>()},
                {"lon", coords.at(0).get<double>()},
            });
        }
        return out;
    }

    nlohmann::json TGeocoder::Search(const std::string& query, const std::string& lang, int limit) {
        if (query.empty()) {
            return nlohmann::json::array();
        }
        const std::string cacheKey = lang + "|" + query;

        {
            std::lock_guard<std::mutex> lock(Mutex);
            auto it = Cache.find(cacheKey);
            if (it != Cache.end()) {
                return it->second;
            }
        }

        // Bias results toward the configured center (Paris by default) so local
        // matches rank above far-away namesakes.
        const std::string url = Endpoint + "?q=" + UrlEncode(query) +
                                "&lang=" + UrlEncode(lang) + "&limit=" + std::to_string(limit) +
                                "&lat=" + std::to_string(BiasLat) + "&lon=" + std::to_string(BiasLon);
        const THttpResponse resp = Http.Get(url);
        if (!resp.Ok()) {
            spdlog::warn("geocode: request failed (status={} err={})", resp.Status, resp.Error);
            return nlohmann::json::array();
        }

        nlohmann::json suggestions = nlohmann::json::array();
        try {
            suggestions = ToSuggestions(nlohmann::json::parse(resp.Body));
        } catch (const std::exception& e) {
            spdlog::warn("geocode: bad response: {}", e.what());
            return nlohmann::json::array();
        }

        {
            std::lock_guard<std::mutex> lock(Mutex);
            Cache[cacheKey] = suggestions;
        }
        return suggestions;
    }
} // namespace NMoses
