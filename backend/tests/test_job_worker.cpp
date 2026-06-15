#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <thread>

#include "moses/server/job_worker.h"
#include "moses/storage/sqlite_storage.h"

#include "test_helpers.h"

using namespace NMoses;

namespace {
    // The worker downloads tiles via the injected HTTP client; the fake returns the
    // same small fixture for every Overpass tile, so the whole pipeline runs with no
    // network. (Elevation/geocode requests just get the same body and degrade.)
    TEST(JobWorker, RunsPipelineToDone) {
        const std::string cacheDir = NMosesTest::TempPath("worker_cache");
        std::filesystem::remove_all(cacheDir);

        TSqliteStorage storage(":memory:");
        NMosesTest::TFakeHttpClient http;
        http.NextBody = NMosesTest::LoadFixtureText("overpass_sample.json");

        TJobWorker::TConfig config;
        config.CacheDir = cacheDir;
        config.ElevationCachePath = cacheDir + "/elevation.json";
        config.ScoringConfigPath = "/no/such/config.json";  // use built-in defaults
        config.ThreadCount = 1;
        config.TileSource = "overpass";    // this test stages Overpass-shaped fixtures
        config.OverpassRetry = {1, 0, 0};  // fake never fails; no sleeping in tests

        TJobWorker worker(storage, http, config);
        worker.Start();

        // A small loop around the fixture's corner A=(48.700, 2.100).
        const std::string token = "testtoken";
        storage.SetValue("jobs", token,
                         {{"state", "pending"},
                          {"request",
                           {{"start", {48.700, 2.100}},
                            {"minLengthMeters", 100},
                            {"maxLengthMeters", 1500},
                            {"solver", "branch_and_bound"},
                            {"maxSolveSeconds", 3}}}});
        worker.Enqueue(token);

        // Poll until the job finishes (generous timeout for sanitizer builds).
        std::string state;
        for (int i = 0; i < 200; ++i) {
            auto doc = storage.GetByKey("jobs", token);
            state = doc ? doc->value("state", "") : "";
            if (state == "done" || state == "error") {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        auto doc = storage.GetByKey("jobs", token);
        ASSERT_TRUE(doc.has_value());
        EXPECT_EQ(state, "done") << "worker should complete; got state=" << state;
        ASSERT_TRUE(doc->contains("routes"));
        EXPECT_TRUE((*doc)["routes"].is_array());
        EXPECT_TRUE(doc->contains("nodesExplored"));

        std::filesystem::remove_all(cacheDir);
    }
} // namespace
