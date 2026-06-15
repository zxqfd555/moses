#include "moses/server/geocode.h"

#include <algorithm>
#include <cctype>
#include <iomanip>
#include <sstream>
#include <unordered_map>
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
        // "drinking_water" -> "Drinking water"; "" -> "".
        std::string Prettify(std::string s) {
            std::replace(s.begin(), s.end(), '_', ' ');
            if (!s.empty()) {
                s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
            }
            return s;
        }

        // The primary line: the feature's own name, or a street address when it has
        // no name (Photon leaves `name` empty for plain addresses).
        std::string BuildName(const nlohmann::json& props) {
            const std::string name = props.value("name", "");
            if (!name.empty()) {
                return name;
            }
            const std::string street = props.value("street", "");
            if (!street.empty()) {
                const std::string house = props.value("housenumber", "");
                return house.empty() ? street : street + " " + house;
            }
            // Last resort: the broadest place name we have.
            for (const char* key : {"city", "county", "state", "country"}) {
                const std::string v = props.value(key, "");
                if (!v.empty()) {
                    return v;
                }
            }
            return "Unknown place";
        }

        // The secondary line: increasingly broad context (city, region, country),
        // skipping anything already shown as the primary name.
        std::string BuildContext(const nlohmann::json& props, const std::string& name) {
            std::vector<std::string> parts;
            auto add = [&](const std::string& v) {
                if (v.empty() || v == name) {
                    return;
                }
                // Avoid immediate duplicates (e.g. city == county).
                if (!parts.empty() && parts.back() == v) {
                    return;
                }
                parts.push_back(v);
            };
            add(props.value("city", ""));  // empty for a town/city itself
            add(props.value("state", ""));
            add(props.value("country", ""));

            std::string out;
            for (const std::string& p : parts) {
                out += out.empty() ? p : ", " + p;
            }
            return out;
        }

        // A friendly category like "Town", "Train station", "Museum" derived from
        // the OSM key/value, for a small tag next to each suggestion.
        std::string BuildCategory(const nlohmann::json& props) {
            const std::string key = props.value("osm_key", "");
            const std::string value = props.value("osm_value", "");

            // Most-specific value first.
            static const std::unordered_map<std::string, std::string> byValue = {
                {"city", "City"},           {"town", "Town"},
                {"village", "Village"},     {"hamlet", "Hamlet"},
                {"suburb", "Suburb"},       {"neighbourhood", "Neighbourhood"},
                {"locality", "Locality"},   {"isolated_dwelling", "Locality"},
                {"station", "Train station"}, {"halt", "Train stop"},
                {"bus_stop", "Bus stop"},   {"aerodrome", "Airport"},
                {"museum", "Museum"},       {"attraction", "Attraction"},
                {"viewpoint", "Viewpoint"}, {"gallery", "Gallery"},
                {"castle", "Castle"},       {"monument", "Monument"},
                {"ruins", "Ruins"},         {"peak", "Peak"},
                {"water", "Water"},         {"river", "River"},
                {"park", "Park"},           {"garden", "Garden"},
                {"hotel", "Hotel"},         {"restaurant", "Restaurant"},
                {"cafe", "Cafe"},           {"hospital", "Hospital"},
                {"university", "University"},{"school", "School"},
            };
            if (auto it = byValue.find(value); it != byValue.end()) {
                return it->second;
            }
            // Otherwise infer from the key.
            if (key == "highway") return "Street";
            if (key == "building" || props.value("type", "") == "house") return "Address";
            if (key == "place") return value.empty() ? "Place" : Prettify(value);
            if (!value.empty()) return Prettify(value);
            if (!key.empty()) return Prettify(key);
            return "Place";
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
            const std::string name = BuildName(props);
            const std::string context = BuildContext(props, name);
            // Full one-line label for the text box once a suggestion is picked.
            const std::string label = context.empty() ? name : name + ", " + context;
            out.push_back({
                {"label", label},
                {"name", name},        // primary line
                {"context", context},  // secondary line (region/country)
                {"category", BuildCategory(props)},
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
