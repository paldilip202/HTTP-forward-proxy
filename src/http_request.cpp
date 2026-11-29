#include "http_request.hpp"

#include <cctype>
#include <sstream>
#include <set>

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    std::size_t b = s.find_first_not_of(" \t");
    if (b == std::string::npos) return "";
    std::size_t e = s.find_last_not_of(" \t");
    return s.substr(b, e - b + 1);
}

bool parse_port(const std::string& s, int& out) {
    if (s.empty() || s.size() > 5) return false;
    for (char c : s)
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    int v = std::stoi(s);
    if (v < 1 || v > 65535) return false;
    out = v;
    return true;
}

// "example.com" or "example.com:8080". IPv6 literals like [::1] are not supported yet.
bool split_host_port(const std::string& hp, int default_port, std::string& host, int& port) {
    if (hp.empty() || hp[0] == '[') return false;
    std::size_t colon = hp.rfind(':');
    if (colon == std::string::npos) {
        host = hp;
        port = default_port;
        return true;
    }
    host = hp.substr(0, colon);
    return !host.empty() && parse_port(hp.substr(colon + 1), port);
}

}  // namespace

std::optional<HttpRequest> parse_request(const std::string& raw) {
    if (raw.find("\r\n\r\n") == std::string::npos) return std::nullopt;

    // 1) request line: METHOD TARGET VERSION
    std::size_t line_end = raw.find("\r\n");
    std::istringstream rl(raw.substr(0, line_end));
    HttpRequest req;
    std::string extra;
    if (!(rl >> req.method >> req.target >> req.version) || (rl >> extra)) return std::nullopt;
    if (req.version != "HTTP/1.1" && req.version != "HTTP/1.0") return std::nullopt;

    // 2) headers, until the blank line
    std::size_t pos = line_end + 2;
    while (true) {
        std::size_t e = raw.find("\r\n", pos);
        if (e == std::string::npos) return std::nullopt;
        if (e == pos) break;  // blank line: end of headers
        std::string line = raw.substr(pos, e - pos);
        pos = e + 2;
        std::size_t colon = line.find(':');
        if (colon == std::string::npos || colon == 0) return std::nullopt;
        
        std::string name = lower(trim(line.substr(0, colon)));
        if (name == "content-length" && req.headers.count(name)) return std::nullopt;  // two lengths: smuggling risk
        req.headers[name] = trim(line.substr(colon + 1));
    }

    // 3) work out host, port, path from the target
    if (req.method == "CONNECT") {  // target looks like "example.com:443"
        if (!split_host_port(req.target, 443, req.host, req.port)) return std::nullopt;
    } else if (req.target.rfind("http://", 0) == 0) {  // absolute form (normal for proxies)
        std::string rest = req.target.substr(7);
        std::size_t slash = rest.find('/');
        std::string authority = rest.substr(0, slash);
        req.path = (slash == std::string::npos) ? "/" : rest.substr(slash);
        if (!split_host_port(authority, 80, req.host, req.port)) return std::nullopt;
    } else if (!req.target.empty() && req.target[0] == '/') {  // origin form: needs Host header
        auto it = req.headers.find("host");
        if (it == req.headers.end()) return std::nullopt;
        req.path = req.target;
        if (!split_host_port(it->second, 80, req.host, req.port)) return std::nullopt;
    } else {
        return std::nullopt;
    }
    return req;
}

std::string build_upstream_request(const HttpRequest& req) {
    // Headers that only make sense between two neighbours, not end to end.
    // We also drop accept-encoding: our cache key ignores it, so we always ask for plain
    // (identity) bodies and every client can be served from the same cached copy.
    static const std::set<std::string> dropped = {
        "connection", "proxy-connection", "keep-alive", "proxy-authorization",
        "te", "trailer", "transfer-encoding", "upgrade", "host", "accept-encoding", "expect"};

    std::string host_header = req.host;
    if (req.port != 80) host_header += ":" + std::to_string(req.port);

    std::string out = req.method + " " + req.path + " HTTP/1.1\r\n";
    out += "Host: " + host_header + "\r\n";
    for (const auto& [name, value] : req.headers) {
        if (dropped.count(name)) continue;
        out += name + ": " + value + "\r\n";
    }
    out += "Accept-Encoding: identity\r\n";
    out += "Connection: close\r\n\r\n";
    return out;
}

std::string cache_key(const HttpRequest& req) {
    return req.method + " " + lower(req.host) + ":" + std::to_string(req.port) + req.path;
}


std::optional<std::size_t> request_body_length(const HttpRequest& req) {
    auto it = req.headers.find("content-length");
    if (it == req.headers.end()) return std::size_t{0};
    const std::string& s = it->second;
    if (s.empty() || s.size() > 15) return std::nullopt;
    for (char c : s)
        if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
    return static_cast<std::size_t>(std::stoull(s));
}