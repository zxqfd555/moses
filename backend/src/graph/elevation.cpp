#include "moses/graph/elevation.h"

#include <cmath>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace NMoses {
    namespace {
        constexpr size_t BATCH_SIZE = 100;  // open-elevation accepts ~100 points/call
    } // namespace

    TElevation::TElevation(IHttpClient& http, std::string cachePath, std::string endpoint)
        : Http(http)
        , CachePath(std::move(cachePath))
        , Endpoint(std::move(endpoint))
    {
        Load();
    }

    int64_t TElevation::Key(const TGeoPoint& p) {
        // ~1e-4 deg (~11 m) grid: fine enough for elevation, coarse enough to share
        // cache entries between nearby polyline points.
        const int64_t lat = static_cast<int64_t>(std::llround(p.Lat * 1e4));
        const int64_t lon = static_cast<int64_t>(std::llround(p.Lon * 1e4));
        return (lat << 24) ^ (lon & 0xFFFFFF);
    }

    void TElevation::Load() {
        if (!std::filesystem::exists(CachePath)) {
            return;
        }
        try {
            std::ifstream in(CachePath);
            nlohmann::json j;
            in >> j;
            for (auto it = j.begin(); it != j.end(); ++it) {
                Cache[std::stoll(it.key())] = it.value().get<double>();
            }
        } catch (const std::exception& e) {
            spdlog::warn("elevation: could not load cache {}: {}", CachePath, e.what());
        }
    }

    void TElevation::Save() const {
        try {
            nlohmann::json j = nlohmann::json::object();
            for (const auto& [key, ele] : Cache) {
                j[std::to_string(key)] = ele;
            }
            std::filesystem::path p(CachePath);
            if (p.has_parent_path()) {
                std::filesystem::create_directories(p.parent_path());
            }
            std::ofstream out(CachePath);
            out << j.dump();
        } catch (const std::exception& e) {
            spdlog::warn("elevation: could not save cache {}: {}", CachePath, e.what());
        }
    }

    std::vector<double> TElevation::Lookup(const std::vector<TGeoPoint>& points) {
        std::vector<double> result(points.size(), std::nan(""));

        // Collect the indices whose elevation we still need.
        std::vector<size_t> missing;
        for (size_t i = 0; i < points.size(); ++i) {
            auto it = Cache.find(Key(points[i]));
            if (it != Cache.end()) {
                result[i] = it->second;
            } else {
                missing.push_back(i);
            }
        }

        // Query the API in batches for the misses.
        for (size_t start = 0; start < missing.size(); start += BATCH_SIZE) {
            const size_t end = std::min(start + BATCH_SIZE, missing.size());

            nlohmann::json body;
            body["locations"] = nlohmann::json::array();
            for (size_t k = start; k < end; ++k) {
                const TGeoPoint& p = points[missing[k]];
                body["locations"].push_back({{"latitude", p.Lat}, {"longitude", p.Lon}});
            }

            const THttpResponse resp = Http.Post(Endpoint, body.dump(), "application/json");
            if (!resp.Ok()) {
                spdlog::warn("elevation: request failed (status={} err={}); leaving gaps",
                             resp.Status, resp.Error);
                continue;  // best-effort: leave these as NaN
            }
            try {
                const nlohmann::json parsed = nlohmann::json::parse(resp.Body);
                const auto& results = parsed.at("results");
                for (size_t k = start; k < end && (k - start) < results.size(); ++k) {
                    const double ele = results.at(k - start).at("elevation").get<double>();
                    result[missing[k]] = ele;
                    Cache[Key(points[missing[k]])] = ele;
                }
            } catch (const std::exception& e) {
                spdlog::warn("elevation: bad response: {}", e.what());
            }
        }

        return result;
    }

    void TElevation::FillRouteElevation(TRoute& route, size_t maxSamples) {
        if (route.Polyline.size() < 2) {
            return;
        }

        // Downsample the polyline to at most maxSamples points (keeps API usage low
        // while still capturing the overall up/down profile).
        std::vector<TGeoPoint> samples;
        const size_t stride = std::max<size_t>(1, route.Polyline.size() / maxSamples);
        for (size_t i = 0; i < route.Polyline.size(); i += stride) {
            samples.push_back(route.Polyline[i]);
        }
        if (samples.back().Lat != route.Polyline.back().Lat ||
            samples.back().Lon != route.Polyline.back().Lon) {
            samples.push_back(route.Polyline.back());
        }

        const std::vector<double> elevations = Lookup(samples);
        Save();

        // Accumulate ascent and descent over consecutive known samples.
        double gain = 0.0;
        double loss = 0.0;
        double prev = std::nan("");
        for (double ele : elevations) {
            if (std::isnan(ele)) {
                continue;
            }
            if (!std::isnan(prev)) {
                const double delta = ele - prev;
                if (delta > 0) {
                    gain += delta;
                } else {
                    loss -= delta;
                }
            }
            prev = ele;
        }
        route.ElevationGainMeters = gain;
        route.ElevationLossMeters = loss;
    }
} // namespace NMoses
