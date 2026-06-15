#pragma once

#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

#include <unistd.h>

#include "moses/util/http_client.h"

#include <nlohmann/json.hpp>

#ifndef MOSES_TEST_DIR
#define MOSES_TEST_DIR "."
#endif

namespace NMosesTest {
    // Absolute path to a file under tests/ (MOSES_TEST_DIR is set by CMake).
    inline std::string FixturePath(const std::string& relative) {
        return std::string(MOSES_TEST_DIR) + "/fixtures/" + relative;
    }

    inline std::string LoadFixtureText(const std::string& relative) {
        const std::string path = FixturePath(relative);
        std::ifstream in(path);
        if (!in) {
            throw std::runtime_error("could not open fixture: " + path);
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    inline nlohmann::json LoadFixtureJson(const std::string& relative) {
        const std::string path = FixturePath(relative);
        std::ifstream in(path);
        if (!in) {
            throw std::runtime_error("could not open fixture: " + path);
        }
        nlohmann::json j;
        in >> j;
        return j;
    }

    // A unique temp path for tests that touch the filesystem (cache, sqlite).
    inline std::string TempPath(const std::string& name) {
        return std::string("/tmp/moses_test_") + std::to_string(::getpid()) + "_" + name;
    }

    // Stage the sample Geofabrik index into a cache dir so TPbfTileSource resolves
    // regions from disk (no network) in tests.
    inline void StageRegionIndex(const std::string& cacheDir) {
        std::filesystem::create_directories(cacheDir);
        std::ofstream out(cacheDir + "/geofabrik-index-v1.json");
        out << LoadFixtureText("geofabrik_index_sample.json");
    }

    // A fake HTTP client that records calls and returns a canned response, so unit
    // tests never touch the network.
    struct TFakeHttpClient : NMoses::IHttpClient {
        long NextStatus = 200;
        std::string NextBody;
        std::string NextError;

        int GetCalls = 0;
        int PostCalls = 0;
        std::vector<std::string> Urls;
        std::vector<std::string> PostBodies;

        NMoses::THttpResponse Get(const std::string& url) override {
            ++GetCalls;
            Urls.push_back(url);
            return {NextStatus, NextBody, NextError};
        }
        NMoses::THttpResponse Post(const std::string& url, const std::string& body,
                                   const std::string&) override {
            ++PostCalls;
            Urls.push_back(url);
            PostBodies.push_back(body);
            return {NextStatus, NextBody, NextError};
        }

        int DownloadCalls = 0;
        // Writes NextBody to destPath (so tests can stage a fake file on disk).
        bool Download(const std::string& url, const std::string& destPath,
                      const NMoses::TDownloadProgress& progress = {}) override {
            ++DownloadCalls;
            Urls.push_back(url);
            if (NextStatus < 200 || NextStatus >= 300) {
                return false;
            }
            std::ofstream out(destPath, std::ios::binary);
            out << NextBody;
            if (progress) {
                progress(static_cast<int64_t>(NextBody.size()), static_cast<int64_t>(NextBody.size()));
            }
            return true;
        }
    };
} // namespace NMosesTest
