#include "http_client.hpp"

#include "common.hpp"

#include <curl/curl.h>

#include <stdexcept>

namespace sonit::hybrid {
namespace {

struct CurlGlobal {
    CurlGlobal() { curl_global_init(CURL_GLOBAL_DEFAULT); }
    ~CurlGlobal() { curl_global_cleanup(); }
};

void ensure_curl_init() {
    static CurlGlobal global;
    (void)global;
}

std::size_t write_callback(char* ptr, std::size_t size, std::size_t nmemb,
                           void* userdata) {
    auto* body = static_cast<std::string*>(userdata);
    const std::size_t bytes = size * nmemb;
    // Cap response body at 32 MiB to guard against runaway responses.
    if (body->size() + bytes > 32u * 1024u * 1024u) return 0;
    body->append(ptr, bytes);
    return bytes;
}

int progress_callback(void* clientp, curl_off_t, curl_off_t, curl_off_t,
                      curl_off_t) {
    const auto* cancel = static_cast<const std::atomic<bool>*>(clientp);
    return (cancel && cancel->load()) ? 1 : 0;
}

HttpResponse perform(const std::string& url, const std::string* post_body,
                     const HttpRequestOptions& options) {
    ensure_curl_init();
    if (options.cancel && options.cancel->load()) {
        throw std::runtime_error("request cancelled");
    }

    CURL* curl = curl_easy_init();
    if (!curl) throw std::runtime_error("curl_easy_init failed");

    struct curl_slist* header_list = nullptr;
    for (const auto& [k, v] : options.headers) {
        const std::string line = k + ": " + v;
        header_list = curl_slist_append(header_list, line.c_str());
    }

    std::string body;
    char error_buf[CURL_ERROR_SIZE]{};

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "SONIT/0.1");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, options.timeout_seconds);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, options.timeout_seconds);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error_buf);

    if (header_list) {
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header_list);
    }
    if (options.insecure_tls) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    }
    if (options.cancel) {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress_callback);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA,
                         const_cast<std::atomic<bool>*>(options.cancel));
    }
    if (post_body != nullptr) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post_body->data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE,
                         static_cast<curl_off_t>(post_body->size()));
    }

    const CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);

    curl_slist_free_all(header_list);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK) {
        if (rc == CURLE_ABORTED_BY_CALLBACK) {
            throw std::runtime_error("request cancelled");
        }
        const std::string detail =
            error_buf[0] ? std::string(error_buf) : curl_easy_strerror(rc);
        throw std::runtime_error("HTTP error: " + redact_url(detail));
    }

    return HttpResponse{status, std::move(body)};
}

} // namespace

HttpResponse http_get(const std::string& url,
                      const HttpRequestOptions& options) {
    return perform(url, nullptr, options);
}

HttpResponse http_post(const std::string& url, const std::string& body,
                       const HttpRequestOptions& options) {
    return perform(url, &body, options);
}

} // namespace sonit::hybrid

