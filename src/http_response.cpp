#include "http_response.hpp"

#include <cctype>
#include <sstream>

namespace {

// Small helpers duplicated from http_request.cpp; we will tidy that in a cleanup step.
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

}  // namespace

std::optional<ResponseHead> parse_response_head(const std::string& response) {
    std::size_t head_end = response.find("\r\n\r\n");
    if (head_end == std::string::npos) return std::nullopt;

    // status line: HTTP/1.x SSS reason
    std::size_t line_end = response.find("\r\n");
    std::istringstream sl(response.substr(0, line_end));
    std::string version, code;
    if (!(sl >> version >> code)) return std::nullopt;
    if (version.rfind("HTTP/1.", 0) != 0 || code.size() != 3) return std::nullopt;
    for (char c : code)
        if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;

    ResponseHead head;
    head.status = std::stoi(code);
    head.body_offset = head_end + 4;

    // headers, until the blank line
    std::size_t pos = line_end + 2;
    while (true) {
        std::size_t e = response.find("\r\n", pos);
        if (e == std::string::npos) return std::nullopt;
        if (e == pos) break;
        std::string line = response.substr(pos, e - pos);
        pos = e + 2;
        std::size_t colon = line.find(':');
        if (colon == std::string::npos || colon == 0) return std::nullopt;
        std::string name = lower(trim(line.substr(0, colon)));
        std::string value = trim(line.substr(colon + 1));
        auto it = head.headers.find(name);
        if (it == head.headers.end()) head.headers[name] = value;
        else it->second += ", " + value;  // repeated header: join the values
    }
    return head;
}