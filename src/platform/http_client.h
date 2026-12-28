#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace platform {

struct HttpRequest {
    std::string url;
    std::string method = "GET";
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    std::size_t maxResponseBytes = 0; // 0: no limit
};

struct HttpResponse {
    unsigned int statusCode = 0;
    std::string contentType;
    std::string body;
};

// Gives up after about 10 seconds, so do not call it on the render thread. On macOS a transfer that keeps moving may take up
// to 60 seconds. True for every answer of the server, whatever its status is. error is English text for the log.
bool SendHttpRequest(const HttpRequest& request, HttpResponse& response, std::string& error);

} // namespace platform
