#pragma once

#include <memory>
#include <string>

namespace NMoses {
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
        // Returns true on a 2xx response written successfully.
        virtual bool Download(const std::string& url, const std::string& destPath) = 0;

        virtual ~IHttpClient() = default;
    };

    // A libcurl-backed client. `timeoutSeconds` bounds each request.
    std::unique_ptr<IHttpClient> CreateCurlHttpClient(long timeoutSeconds = 60);
} // namespace NMoses
