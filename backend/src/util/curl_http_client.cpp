#include "moses/util/http_client.h"

#include <cstdio>
#include <mutex>

#include <curl/curl.h>

namespace NMoses {
    namespace {
        // libcurl global init/cleanup must happen once per process. A function-local
        // static guarantees that in a thread-safe way.
        void EnsureCurlGlobalInit() {
            static std::once_flag flag;
            std::call_once(flag, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
        }

        // Accumulates the response body into the std::string passed via userdata.
        size_t WriteCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
            auto* out = static_cast<std::string*>(userdata);
            out->append(ptr, size * nmemb);
            return size * nmemb;
        }

        class TCurlHttpClient : public IHttpClient {
        public:
            explicit TCurlHttpClient(long timeoutSeconds)
                : TimeoutSeconds(timeoutSeconds)
            {
                EnsureCurlGlobalInit();
            }

            THttpResponse Get(const std::string& url) override {
                return Perform(url, /*post=*/false, {}, {});
            }

            THttpResponse Post(const std::string& url, const std::string& body,
                               const std::string& contentType) override {
                return Perform(url, /*post=*/true, body, contentType);
            }

            bool Download(const std::string& url, const std::string& destPath) override {
                FILE* file = std::fopen(destPath.c_str(), "wb");
                if (!file) {
                    return false;
                }
                CURL* curl = curl_easy_init();
                if (!curl) {
                    std::fclose(file);
                    return false;
                }
                curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
                curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, nullptr);  // default: fwrite
                curl_easy_setopt(curl, CURLOPT_WRITEDATA, file);
                curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);  // Geofabrik redirects
                curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 30L);
                // No total timeout: a 300+ MB extract can take a while.
                curl_easy_setopt(curl, CURLOPT_USERAGENT, "moses-hike-router/0.1");

                const CURLcode rc = curl_easy_perform(curl);
                long status = 0;
                if (rc == CURLE_OK) {
                    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
                }
                curl_easy_cleanup(curl);
                std::fclose(file);
                return rc == CURLE_OK && status >= 200 && status < 300;
            }

        private:
            long TimeoutSeconds;

            THttpResponse Perform(const std::string& url, bool post, const std::string& body,
                                  const std::string& contentType) {
                THttpResponse response;
                CURL* curl = curl_easy_init();
                if (!curl) {
                    response.Error = "curl_easy_init failed";
                    return response;
                }

                curl_slist* headers = nullptr;
                curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
                curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
                curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.Body);
                curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
                curl_easy_setopt(curl, CURLOPT_TIMEOUT, TimeoutSeconds);
                curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
                // Public OSM services require a descriptive User-Agent.
                curl_easy_setopt(curl, CURLOPT_USERAGENT, "moses-hike-router/0.1");

                if (post) {
                    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
                    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
                    if (!contentType.empty()) {
                        const std::string header = "Content-Type: " + contentType;
                        headers = curl_slist_append(headers, header.c_str());
                        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
                    }
                }

                const CURLcode rc = curl_easy_perform(curl);
                if (rc != CURLE_OK) {
                    response.Error = curl_easy_strerror(rc);
                } else {
                    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.Status);
                }

                if (headers) {
                    curl_slist_free_all(headers);
                }
                curl_easy_cleanup(curl);
                return response;
            }
        };
    } // namespace

    std::unique_ptr<IHttpClient> CreateCurlHttpClient(long timeoutSeconds) {
        return std::make_unique<TCurlHttpClient>(timeoutSeconds);
    }
} // namespace NMoses
