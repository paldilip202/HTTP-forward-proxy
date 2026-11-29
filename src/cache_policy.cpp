#include "cache_policy.hpp"

#include <cctype>
#include <map>
#include <sstream>

#include "http_response.hpp"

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

// "no-store, max-age=60" -> {"no-store": "", "max-age": "60"}
std::map<std::string, std::string> parse_directives(const std::string& value) {
    std::map<std::string, std::string> out;
    std::stringstream ss(value);
    std::string item;
    while (std::getline(ss, item, ',')) {
        item = trim(item);
        if (item.empty()) continue;
        std::size_t eq = item.find('=');
        std::string name = lower(trim(item.substr(0, eq)));
        std::string val = (eq == std::string::npos) ? "" : trim(item.substr(eq + 1));
        if (val.size() >= 2 && val.front() == '"' && val.back() == '"')
            val = val.substr(1, val.size() - 2);
        out[name] = val;
    }
    return out;
}

bool parse_number(const std::string& s, long long& out) {
    if (s.empty() || s.size() > 10) return false;
    for (char c : s)
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    out = std::stoll(s);
    return true;
}

CacheDecision reject(const std::string& why) {
    CacheDecision d;
    d.reason = why;
    return d;
}

// Did we receive the whole body? Protects us from caching a page that was cut short.
bool body_is_complete(const ResponseHead& head, const std::string& response) {
    const std::size_t body_size = response.size() - head.body_offset;

    auto te = head.headers.find("transfer-encoding");
    if (te != head.headers.end() && lower(te->second).find("chunked") != std::string::npos) {
        static const std::string end_marker = "0\r\n\r\n";  // the zero-length last chunk
        return body_size >= end_marker.size() &&
               response.compare(response.size() - end_marker.size(), end_marker.size(),
                                end_marker) == 0;
    }
    auto cl = head.headers.find("content-length");
    if (cl != head.headers.end()) {
        long long expected = 0;
        if (!parse_number(cl->second, expected)) return false;
        return static_cast<long long>(body_size) == expected;
    }
    return false;  // no length information: we cannot tell if it was cut short, nor replay it on a kept-alive connection
}

}  // namespace

CacheDecision decide_cache(const HttpRequest& req, const std::string& response,
                           std::chrono::seconds default_ttl, std::chrono::seconds max_ttl) {
    if (req.headers.count("authorization")) return reject("request has Authorization");

    auto head = parse_response_head(response);
    if (!head) return reject("unparseable response");
    if (head->status != 200) return reject("status " + std::to_string(head->status));
    if (head->headers.count("set-cookie")) return reject("Set-Cookie");

    // We always ask upstream for identity encoding, so Vary: Accept-Encoding is harmless.
    auto vary = head->headers.find("vary");
    if (vary != head->headers.end() && lower(trim(vary->second)) != "accept-encoding")
        return reject("Vary: " + vary->second);

    std::map<std::string, std::string> cc;
    auto cch = head->headers.find("cache-control");
    if (cch != head->headers.end()) cc = parse_directives(cch->second);
    if (cc.count("no-store")) return reject("no-store");
    if (cc.count("private")) return reject("private");
    if (cc.count("no-cache")) return reject("no-cache");  // we cannot revalidate yet

    if (!body_is_complete(*head, response)) return reject("incomplete body or no length information");

    std::chrono::seconds ttl = default_ttl;
    auto sm = cc.find("s-maxage");  // shared caches (like us) prefer s-maxage
    auto ma = cc.find("max-age");
    const std::string* chosen =
        (sm != cc.end()) ? &sm->second : (ma != cc.end() ? &ma->second : nullptr);
    if (chosen) {
        long long secs = 0;
        if (!parse_number(*chosen, secs)) return reject("invalid max-age");
        ttl = std::chrono::seconds(secs);
    }
    if (ttl > max_ttl) ttl = max_ttl;
    if (ttl.count() <= 0) return reject("max-age=0");

    CacheDecision d;
    d.cacheable = true;
    d.ttl = ttl;
    return d;
}