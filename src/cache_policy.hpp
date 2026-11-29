#pragma once
#include <chrono>
#include <string>

#include "http_request.hpp"

struct CacheDecision {
    bool cacheable = false;
    std::chrono::seconds ttl{0};
    std::string reason;  // why we did not cache (for logs and tests)
};

// Decides whether a complete upstream response may be stored, and for how long.
CacheDecision decide_cache(const HttpRequest& req, const std::string& response,
                           std::chrono::seconds default_ttl = std::chrono::seconds(60),
                           std::chrono::seconds max_ttl = std::chrono::seconds(3600));