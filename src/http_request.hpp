#pragma once
#include <map>
#include <optional>
#include <string>

struct HttpRequest {
    std::string method;   // "GET", "CONNECT", ...
    std::string target;   // exactly as sent by the client
    std::string version;  // "HTTP/1.1"
    std::string host;     // "example.com"
    int port = 80;
    std::string path;     // "/logo.png?v=2" (empty for CONNECT)
    std::map<std::string, std::string> headers;  // names lowercased
};

// Returns nullopt if the request is malformed or unsupported.
// `raw` must contain the complete header block ending in \r\n\r\n.
std::optional<HttpRequest> parse_request(const std::string& raw);

// The request text we send to the upstream server: origin-form path,
// Host header, proxy-only headers removed, Connection: close added.
std::string build_upstream_request(const HttpRequest& req);


// Identifies "the same page": method + lowercase host + port + path.
// Unrelated headers (User-Agent, Cookie, ...) are deliberately ignored.
std::string cache_key(const HttpRequest& req);