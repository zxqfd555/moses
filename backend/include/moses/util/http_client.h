#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace NMoses {
    // Reports download progress: bytes received so far, and the total size the
    // server advertised (0 while still unknown). Called periodically during a
    // streamed download so callers can show a progress bar.
    using TDownloadProgress = std::function<void(int64_t nowBytes, int64_t totalBytes)>;

    struct THttpResponse {
        long Status = 0;       // HTTP status code (0 means the request never completed)
        std::string Body;      // response body
        std::string Error;     // transport-level error message, empty on success

        bool Ok() const {
            return Status >= 200 && Status < 300 && Error.empty();
        }
    };

    // Outbound HTTP(S) client used to reach external services (Overpass, Photon,
    // the elevation API). It is an interface so unit tests can inject a fake and
    // never touch the network.
    class IHttpClient {
    public:
        virtual THttpResponse Get(const std::string& url) = 0;
        virtual THttpResponse Post(const std::string& url, const std::string& body,
                                   const std::string& contentType) = 0;

        // Stream a URL straight to a file on disk (for large downloads like a
        // regional .osm.pbf, where holding the body in memory would be wasteful).
        // Returns true on a 2xx response written successfully. `progress`, if set,
        // is called periodically with bytes-so-far / total.
        virtual bool Download(const std::string& url, const std::string& destPath,
                              const TDownloadProgress& progress = {}) = 0;

        // Best-effort size of a URL via a HEAD request, in bytes; -1 if unknown.
        // Default implementation returns -1 (used by test fakes that don't care).
        virtual long long ContentLength(const std::string& /*url*/) { return -1; }

        virtual ~IHttpClient() = default;
    };

    // A libcurl-backed client. `timeoutSeconds` bounds each request.
    std::unique_ptr<IHttpClient> CreateCurlHttpClient(long timeoutSeconds = 60);
} // namespace NMoses
