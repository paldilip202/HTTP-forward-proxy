#include <chrono>
#include <iostream>
#include <string>
#include <vector>

#include "cache_policy.hpp"

static int failures = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::cerr << "FAIL line " << __LINE__ << ": " #cond << "\n"; \
            ++failures;                                                  \
        }                                                                \
    } while (0)

static HttpRequest get_request(const std::string& extra_header = "") {
    auto r = parse_request("GET http://example.com/ HTTP/1.1\r\n" + extra_header + "\r\n");
    return *r;
}

static std::string response(int status, const std::vector<std::string>& headers,
                            const std::string& body) {
    std::string out = "HTTP/1.1 " + std::to_string(status) + " X\r\n";
    for (const auto& h : headers) out += h + "\r\n";
    return out + "\r\n" + body;
}

int main() {
    using std::chrono::seconds;
    const HttpRequest req = get_request();

    {   // plain 200 with a correct Content-Length: cached for the default time
        auto d = decide_cache(req, response(200, {"Content-Length: 5"}, "hello"));
        CHECK(d.cacheable && d.ttl == seconds(60));
    }
    {   // max-age is honored and header names are case-insensitive
        auto d = decide_cache(req, response(200, {"CACHE-CONTROL: Max-Age=120", "Content-Length: 5"}, "hello"));
        CHECK(d.cacheable && d.ttl == seconds(120));
    }
    {   // a shared cache prefers s-maxage
        auto d = decide_cache(req, response(200, {"Cache-Control: max-age=120, s-maxage=30", "Content-Length: 5"}, "hello"));
        CHECK(d.cacheable && d.ttl == seconds(30));
    }
    {   // very long lifetimes are capped at one hour
        auto d = decide_cache(req, response(200, {"Cache-Control: max-age=99999999", "Content-Length: 5"}, "hello"));
        CHECK(d.cacheable && d.ttl == seconds(3600));
    }
    {   // Vary: Accept-Encoding is fine because we always ask for identity encoding
        auto d = decide_cache(req, response(200, {"Vary: Accept-Encoding", "Content-Length: 5"}, "hello"));
        CHECK(d.cacheable);
    }
    {   // a complete chunked body is cached
        auto d = decide_cache(req, response(200, {"Transfer-Encoding: chunked"}, "5\r\nhello\r\n0\r\n\r\n"));
        CHECK(d.cacheable);
    }
    {   // no length information at all: allowed (known limitation, cannot detect a cut-short body)
        auto d = decide_cache(req, response(200, {}, "hello"));
        CHECK(d.cacheable);
    }

    const std::vector<std::string> must_not_cache = {
        "Cache-Control: no-store", "Cache-Control: private", "Cache-Control: no-cache",
        "Cache-Control: max-age=0", "Cache-Control: max-age=abc", "Set-Cookie: id=1",
        "Vary: Cookie", "Vary: *", "Vary: Accept-Encoding, User-Agent"};
    for (const auto& h : must_not_cache) {
        auto d = decide_cache(req, response(200, {h, "Content-Length: 5"}, "hello"));
        if (d.cacheable) std::cerr << "should not be cacheable: " << h << "\n";
        CHECK(!d.cacheable);
    }

    {   // requests with Authorization are never cached
        auto d = decide_cache(get_request("Authorization: Bearer abc\r\n"),
                              response(200, {"Content-Length: 5"}, "hello"));
        CHECK(!d.cacheable);
    }
    {   // only 200 for now
        CHECK(!decide_cache(req, response(404, {"Content-Length: 5"}, "hello")).cacheable);
    }
    {   // truncated bodies are never cached
        CHECK(!decide_cache(req, response(200, {"Content-Length: 10"}, "hello")).cacheable);
        CHECK(!decide_cache(req, response(200, {"Transfer-Encoding: chunked"}, "5\r\nhello\r\n")).cacheable);
    }
    {   // garbage must be rejected, never crash
        CHECK(!decide_cache(req, "not http at all").cacheable);
        CHECK(!decide_cache(req, "").cacheable);
    }

    if (failures == 0) std::cout << "all checks passed\n";
    return failures == 0 ? 0 : 1;
}