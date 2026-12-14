#pragma once

#include <atomic>
#include <string>
#include <utility>
#include <vector>

namespace sonit::hybrid {

struct HttpResponse {
    long status = 0;
    std::string body;
};

struct HttpRequestOptions {
    std::vector<std::pair<std::string, std::string>> headers;
    long timeout_seconds = 15;
    bool insecure_tls = false;
    const std::atomic<bool>* cancel = nullptr;
};

HttpResponse http_get(const std::string& url,
                      const HttpRequestOptions& options = {});

HttpResponse http_post(const std::string& url,
                       const std::string& body,
                       const HttpRequestOptions& options = {});

} // namespace sonit::hybrid

