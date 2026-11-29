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