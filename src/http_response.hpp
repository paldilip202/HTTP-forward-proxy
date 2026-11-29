#pragma once
#include <cstddef>
#include <map>
#include <optional>
#include <string>

struct ResponseHead {
    int status = 0;
    std::map<std::string, std::string> headers;  // names lowercased; repeated headers joined with ", "
    std::size_t body_offset = 0;                 // where the body starts inside the raw response
};

// Parses "HTTP/1.x 200 OK\r\nName: value\r\n...\r\n\r\n". Returns nullopt if malformed.
std::optional<ResponseHead> parse_response_head(const std::string& response);

// How the end of a response body is signalled (RFC 9112, section 6.3).
struct ResponseFraming {
    enum class Kind { NoBody, Length, Chunked, UntilClose };
    Kind kind = Kind::UntilClose;
    std::size_t length = 0;  // only meaningful for Kind::Length
};

ResponseFraming response_framing(const ResponseHead& head, const std::string& request_method);

// Takes a response head ("status line + headers + blank line"), removes the headers that only
// concern one connection (Connection, Keep-Alive, Proxy-Connection) and, if `connection_value`
// is not null, adds "Connection: <value>". Every other line is kept exactly as it was.
std::string rewrite_response_head(const std::string& head, const char* connection_value);