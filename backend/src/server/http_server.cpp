#include "moses/server/http_server.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <random>

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "moses/formats/json.h"
#include "moses/formats/route.h"
#include "moses/server/gpx.h"

namespace NMoses {
    std::string GenerateToken() {
        // 128 bits of randomness rendered as hex. random_device is fine here: a
        // token only needs to be unguessable and unique, not cryptographically hard.
        static thread_local std::mt19937_64 rng(std::random_device{}());
        const uint64_t hi = rng();
        const uint64_t lo = rng();
        char buf[33];
        std::snprintf(buf, sizeof(buf), "%016llx%016llx", static_cast<unsigned long long>(hi),
                      static_cast<unsigned long long>(lo));
        return std::string(buf);
    }

    namespace {
        void AddCors(httplib::Response& res) {
            // The frontend dev server lives on a different port; allow it.
            res.set_header("Access-Control-Allow-Origin", "*");
            res.set_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
            res.set_header("Access-Control-Allow-Headers", "Content-Type");
        }

        void SendJson(httplib::Response& res, const nlohmann::json& j, int status = 200) {
            AddCors(res);
            res.status = status;
            res.set_content(j.dump(), "application/json");
        }

        // Maintenance mode: when MOSES_MAINTENANCE is set to a truthy value the
        // frontend closes the home page and shows a "stay tuned" notice. Read live
        // from the environment so flipping it only needs a restart, not a rebuild.
        bool MaintenanceMode() {
            const char* v = std::getenv("MOSES_MAINTENANCE");
            if (!v) {
                return false;
            }
            const std::string s(v);
            return s == "1" || s == "true" || s == "yes" || s == "on";
        }
    } // namespace

    THttpServer::THttpServer(IDurableStorage& storage, TGeocoder& geocoder, TJobWorker& worker,
                             std::string staticDir)
        : Storage(storage)
        , Geocoder(geocoder)
        , Worker(worker)
        , StaticDir(std::move(staticDir))
    {
    }

    void THttpServer::Run(const std::string& host, int port) {
        httplib::Server server;

        // Preflight for any /api route.
        server.Options(R"(/api/.*)", [](const httplib::Request&, httplib::Response& res) {
            AddCors(res);
            res.status = 204;
        });

        server.Get("/api/health", [](const httplib::Request&, httplib::Response& res) {
            SendJson(res, {{"ok", true}});
        });

        // --- Geocode autocomplete ---
        server.Get("/api/geocode", [this](const httplib::Request& req, httplib::Response& res) {
            const std::string q = req.has_param("q") ? req.get_param_value("q") : "";
            const std::string lang = req.has_param("lang") ? req.get_param_value("lang") : "en";
            SendJson(res, Geocoder.Search(q, lang));
        });

        // --- Check whether a search would need a (big, one-time) map download ---
        server.Post("/api/search/check", [this](const httplib::Request& req,
                                                httplib::Response& res) {
            TRouteRequest request;
            try {
                request = nlohmann::json::parse(req.body).get<TRouteRequest>();
            } catch (const std::exception& e) {
                SendJson(res, {{"error", std::string("invalid request: ") + e.what()}}, 400);
                return;
            }
            const auto plan = Worker.PlanDownload(request);
            nlohmann::json regions = nlohmann::json::array();
            int totalMb = 0;
            for (const auto& r : plan) {
                regions.push_back({{"name", r.Name}, {"approxSizeMb", r.ApproxSizeMb}});
                totalMb += r.ApproxSizeMb;
            }
            SendJson(res, {{"needsDownload", !plan.empty()},
                           {"regions", regions},
                           {"approxSizeMb", totalMb}});
        });

        // --- Start a search ---
        server.Post("/api/search", [this](const httplib::Request& req, httplib::Response& res) {
            nlohmann::json body;
            try {
                body = nlohmann::json::parse(req.body);
                // Validate by attempting to parse a request out of it.
                (void)body.get<TRouteRequest>();
            } catch (const std::exception& e) {
                SendJson(res, {{"error", std::string("invalid request: ") + e.what()}}, 400);
                return;
            }

            const std::string token = GenerateToken();
            Storage.SetValue("jobs", token, {{"state", "pending"}, {"request", body}});
            Worker.Enqueue(token);
            SendJson(res, {{"token", token}});
        });

        // --- Poll a search ---
        server.Get(R"(/api/search/([^/]+))", [this](const httplib::Request& req,
                                                    httplib::Response& res) {
            const std::string token = req.matches[1];
            auto doc = Storage.GetByKey("jobs", token);
            if (!doc) {
                SendJson(res, {{"error", "unknown token"}}, 404);
                return;
            }
            SendJson(res, *doc);
        });

        // --- Download a route as GPX ---
        server.Get(R"(/api/route/([^/]+)/(\d+)\.gpx)", [this](const httplib::Request& req,
                                                              httplib::Response& res) {
            const std::string token = req.matches[1];
            const size_t index = std::stoul(req.matches[2]);
            auto doc = Storage.GetByKey("jobs", token);
            if (!doc || !doc->contains("routes") || index >= (*doc)["routes"].size()) {
                AddCors(res);
                res.status = 404;
                res.set_content("route not found", "text/plain");
                return;
            }
            const TRoute route = (*doc)["routes"][index].get<TRoute>();
            AddCors(res);
            res.set_header("Content-Disposition",
                           "attachment; filename=\"moses-route-" + std::to_string(index) + ".gpx\"");
            res.set_content(RouteToGpx(route, "Moses route " + std::to_string(index + 1)),
                            "application/gpx+xml");
        });

        // --- Runtime client config (maintenance flag, etc.) ---
        server.Get("/api/config", [](const httplib::Request&, httplib::Response& res) {
            SendJson(res, {{"maintenance", MaintenanceMode()}});
        });

        // --- Aggregate search statistics (for the hidden /stats dashboard) ---
        server.Get("/api/stats", [this](const httplib::Request&, httplib::Response& res) {
            const std::vector<nlohmann::json> jobs = Storage.GetValues("jobs", {});
            const int64_t now = static_cast<int64_t>(std::time(nullptr));
            const int64_t dayStart = now - (now % 86400);  // UTC midnight
            const int64_t weekAgo = now - 7 * 86400;

            // One rolling bucket of counts (searches / solve time / route variants).
            struct TBucket {
                int64_t searches = 0;
                int64_t completed = 0;  // jobs that finished with a solve time
                double solveMsSum = 0.0;
                int64_t solveMsCount = 0;
                double routesSum = 0.0;
                int64_t routesCount = 0;
                void Add(const nlohmann::json& debug, const nlohmann::json& doc) {
                    ++searches;
                    if (doc.contains("solveMs") && doc["solveMs"].is_number()) {
                        solveMsSum += doc["solveMs"].get<double>();
                        ++solveMsCount;
                    }
                    if (debug.contains("routesReturned") && debug["routesReturned"].is_number()) {
                        routesSum += debug["routesReturned"].get<double>();
                        ++routesCount;
                    }
                }
                nlohmann::json ToJson() const {
                    return {{"searches", searches},
                            {"avgSolveMs", solveMsCount ? solveMsSum / solveMsCount : 0.0},
                            {"avgRoutes", routesCount ? routesSum / routesCount : 0.0}};
                }
            };
            TBucket today, week, allTime;
            // Top start points, grouped by coordinate rounded to ~110 m.
            std::map<std::string, std::pair<int64_t, std::array<double, 2>>> starts;

            for (const auto& doc : jobs) {
                if (!doc.contains("debug") || !doc["debug"].is_object()) {
                    continue;
                }
                const auto& debug = doc["debug"];
                allTime.Add(debug, doc);
                int64_t created = 0;
                if (debug.contains("createdAt") && debug["createdAt"].is_number()) {
                    created = debug["createdAt"].get<int64_t>();
                }
                if (created >= dayStart) {
                    today.Add(debug, doc);
                }
                if (created >= weekAgo) {
                    week.Add(debug, doc);
                }
                if (debug.contains("start") && debug["start"].is_array() &&
                    debug["start"].size() == 2) {
                    const double lat = debug["start"][0].get<double>();
                    const double lon = debug["start"][1].get<double>();
                    char key[48];
                    std::snprintf(key, sizeof(key), "%.3f,%.3f", lat, lon);
                    auto& entry = starts[key];
                    entry.first += 1;
                    entry.second = {lat, lon};
                }
            }

            std::vector<std::pair<std::string, std::pair<int64_t, std::array<double, 2>>>>
                sorted(starts.begin(), starts.end());
            std::sort(sorted.begin(), sorted.end(),
                      [](const auto& a, const auto& b) { return a.second.first > b.second.first; });
            nlohmann::json topStarts = nlohmann::json::array();
            for (size_t i = 0; i < sorted.size() && i < 10; ++i) {
                topStarts.push_back({{"lat", sorted[i].second.second[0]},
                                     {"lon", sorted[i].second.second[1]},
                                     {"count", sorted[i].second.first}});
            }

            SendJson(res, {{"today", today.ToJson()},
                           {"week", week.ToJson()},
                           {"allTime", allTime.ToJson()},
                           {"topStarts", topStarts}});
        });

        // --- Optionally serve the built frontend ---
        if (!StaticDir.empty()) {
            if (!server.set_mount_point("/", StaticDir)) {
                spdlog::warn("could not mount static dir {}", StaticDir);
            }
        }

        spdlog::info("moses_server listening on http://{}:{}", host, port);
        if (!server.listen(host, port)) {
            spdlog::error("failed to bind {}:{}", host, port);
        }
    }
} // namespace NMoses
