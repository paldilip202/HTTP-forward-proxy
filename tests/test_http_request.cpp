#include <iostream>

#include "http_request.hpp"

static int failures = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::cerr << "FAIL line " << __LINE__ << ": " #cond << "\n"; \
            ++failures;                                                  \
        }                                                                \
    } while (0)

int main() {
    {   // request body length
        auto none = parse_request("GET http://example.com/ HTTP/1.1\r\n\r\n");
        CHECK(none.has_value() && request_body_length(*none) == 0u);
        auto post = parse_request("POST http://example.com/ HTTP/1.1\r\nContent-Length: 11\r\n\r\n");
        CHECK(post.has_value() && request_body_length(*post) == 11u);
        auto bad = parse_request("POST http://example.com/ HTTP/1.1\r\nContent-Length: abc\r\n\r\n");
        CHECK(bad.has_value() && !request_body_length(*bad).has_value());
    }
    {   // two Content-Length headers could be abused for request smuggling: reject
        CHECK(!parse_request("POST http://example.com/ HTTP/1.1\r\n"
                             "Content-Length: 3\r\nContent-Length: 4\r\n\r\n").has_value());
    }
    {   // Expect is answered by the proxy itself, not forwarded; the body length is kept
        auto r = parse_request("POST http://example.com/a HTTP/1.1\r\n"
                               "Expect: 100-continue\r\nContent-Length: 3\r\n\r\n");
        CHECK(r.has_value());
        std::string up = build_upstream_request(*r);
        CHECK(up.find("expect") == std::string::npos);
        CHECK(up.find("content-length: 3\r\n") != std::string::npos);
    }
    {   // cache keys ignore host case and unrelated headers
        auto a = parse_request("GET http://Example.COM/x HTTP/1.1\r\nUser-Agent: one\r\n\r\n");
        auto b = parse_request("GET http://example.com/x HTTP/1.1\r\nUser-Agent: two\r\n\r\n");
        CHECK(a.has_value() && b.has_value());
        CHECK(cache_key(*a) == cache_key(*b));
        CHECK(cache_key(*a) == "GET example.com:80/x");
    }
    {   // we always ask upstream for an unencoded body
        auto r = parse_request("GET http://example.com/a HTTP/1.1\r\nAccept-Encoding: gzip, br\r\n\r\n");
        CHECK(r.has_value());
        std::string up = build_upstream_request(*r);
        CHECK(up.find("Accept-Encoding: identity\r\n") != std::string::npos);
        CHECK(up.find("gzip") == std::string::npos);
    }
    {   // normal proxy request
        auto r = parse_request("GET http://example.com/logo.png?v=2 HTTP/1.1\r\n"
                               "Host: example.com\r\nUser-Agent: test\r\n\r\n");
        CHECK(r.has_value());
        CHECK(r->method == "GET");
        CHECK(r->host == "example.com");
        CHECK(r->port == 80);
        CHECK(r->path == "/logo.png?v=2");
        CHECK(r->headers.at("user-agent") == "test");
    }
    {   // explicit port
        auto r = parse_request("GET http://localhost:9000/ HTTP/1.1\r\n\r\n");
        CHECK(r.has_value() && r->host == "localhost" && r->port == 9000 && r->path == "/");
    }
    {   // no path means "/"
        auto r = parse_request("GET http://example.com HTTP/1.1\r\n\r\n");
        CHECK(r.has_value() && r->path == "/");
    }
    {   // CONNECT (HTTPS tunnel, used in a later phase)
        auto r = parse_request("CONNECT example.com:443 HTTP/1.1\r\nHost: example.com:443\r\n\r\n");
        CHECK(r.has_value() && r->method == "CONNECT" && r->host == "example.com" && r->port == 443);
    }
    {   // origin form uses the Host header
        auto r = parse_request("GET /a HTTP/1.1\r\nHost: example.org:8081\r\n\r\n");
        CHECK(r.has_value() && r->host == "example.org" && r->port == 8081 && r->path == "/a");
    }
    {   // header names are case-insensitive
        auto r = parse_request("GET http://example.com/ HTTP/1.1\r\nHOST: example.com\r\n\r\n");
        CHECK(r.has_value() && r->headers.at("host") == "example.com");
    }

    // malformed or unsupported input must be rejected, never crash
    CHECK(!parse_request("GET http://example.com/ HTTP/1.1\r\n").has_value());       // no blank line
    CHECK(!parse_request("GET http://example.com/\r\n\r\n").has_value());            // no version
    CHECK(!parse_request("GET http://example.com/ HTTP/2.0\r\n\r\n").has_value());   // bad version
    CHECK(!parse_request("GET /a HTTP/1.1\r\n\r\n").has_value());                    // no Host
    CHECK(!parse_request("GET http://example.com/ HTTP/1.1\r\nNoColon\r\n\r\n").has_value());
    CHECK(!parse_request("GET http://example.com:99999/ HTTP/1.1\r\n\r\n").has_value());
    CHECK(!parse_request("").has_value());

    if (failures == 0) std::cout << "all checks passed\n";
    return failures == 0 ? 0 : 1;
}