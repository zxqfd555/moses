#include "moses/server/http_server.h"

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
