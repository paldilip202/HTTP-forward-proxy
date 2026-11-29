#include <iostream>
#include <string>

#include "http_response.hpp"

static int failures = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::cerr << "FAIL line " << __LINE__ << ": " #cond << "\n"; \
            ++failures;                                                  \
        }                                                                \
    } while (0)

using Kind = ResponseFraming::Kind;

int main() {
    {   // Content-Length, and HEAD never has a body even if Content-Length is present
        auto r = parse_response_head("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n");
        CHECK(r.has_value());
        CHECK(response_framing(*r, "GET").kind == Kind::Length);
        CHECK(response_framing(*r, "GET").length == 5u);
        CHECK(response_framing(*r, "HEAD").kind == Kind::NoBody);
    }
    {   // chunked wins over Content-Length
        auto r = parse_response_head(
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 5\r\n\r\n");
        CHECK(r.has_value() && response_framing(*r, "GET").kind == Kind::Chunked);
    }
    {   // neither: the body ends when the website closes the connection
        auto r = parse_response_head("HTTP/1.1 200 OK\r\n\r\n");
        CHECK(r.has_value() && response_framing(*r, "GET").kind == Kind::UntilClose);
    }
    {   // 204 and 304 have no body, even when a length is announced
        auto a = parse_response_head("HTTP/1.1 204 No Content\r\n\r\n");
        auto b = parse_response_head("HTTP/1.1 304 Not Modified\r\nContent-Length: 100\r\n\r\n");
        CHECK(a.has_value() && response_framing(*a, "GET").kind == Kind::NoBody);
        CHECK(b.has_value() && response_framing(*b, "GET").kind == Kind::NoBody);
    }
    {   // a garbage Content-Length cannot be trusted
        auto r = parse_response_head("HTTP/1.1 200 OK\r\nContent-Length: abc\r\n\r\n");
        CHECK(r.has_value() && response_framing(*r, "GET").kind == Kind::UntilClose);
    }
    {   // connection headers are removed, everything else (even repeated headers) is kept verbatim
        const std::string head =
            "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\nKeep-Alive: timeout=5\r\n"
            "Set-Cookie: a=1\r\nSet-Cookie: b=2\r\n\r\n";
        CHECK(rewrite_response_head(head, "keep-alive") ==
              "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nSet-Cookie: a=1\r\nSet-Cookie: b=2\r\n"
              "Connection: keep-alive\r\n\r\n");
        CHECK(rewrite_response_head(head, nullptr) ==
              "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nSet-Cookie: a=1\r\nSet-Cookie: b=2\r\n\r\n");
        CHECK(rewrite_response_head("HTTP/1.1 200 OK\r\nCONNECTION: Keep-Alive\r\n\r\n", "close") ==
              "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n");
    }

    if (failures == 0) std::cout << "all checks passed\n";
    return failures == 0 ? 0 : 1;
}