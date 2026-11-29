#include "http_response.hpp"

#include <cctype>
#include <sstream>
#include <set>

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


ResponseFraming response_framing(const ResponseHead& head, const std::string& request_method) {
    ResponseFraming f;
    if (request_method == "HEAD" || (head.status >= 100 && head.status < 200) ||
        head.status == 204 || head.status == 304) {
        f.kind = ResponseFraming::Kind::NoBody;  // these never have a body
        return f;
    }
    auto te = head.headers.find("transfer-encoding");
    if (te != head.headers.end() && lower(te->second).find("chunked") != std::string::npos) {
        f.kind = ResponseFraming::Kind::Chunked;  // chunked wins over Content-Length
        return f;
    }
    auto cl = head.headers.find("content-length");
    if (cl != head.headers.end()) {
        const std::string& s = cl->second;
        bool digits = !s.empty() && s.size() <= 15;
        for (char c : s)
            if (!std::isdigit(static_cast<unsigned char>(c))) digits = false;
        if (digits) {
            f.kind = ResponseFraming::Kind::Length;
            f.length = static_cast<std::size_t>(std::stoull(s));
        }
    }
    return f;  // otherwise UntilClose
}

std::string rewrite_response_head(const std::string& head, const char* connection_value) {
    static const std::set<std::string> connection_headers = {"connection", "keep-alive",
                                                             "proxy-connection"};
    std::string out;
    std::size_t pos = 0;
    bool first = true;  // the first line is the status line: always kept
    while (pos < head.size()) {
        std::size_t e = head.find("\r\n", pos);
        if (e == std::string::npos) e = head.size();
        std::string line = head.substr(pos, e - pos);
        pos = (e == head.size()) ? e : e + 2;
        if (line.empty()) break;  // blank line: end of the head
        if (!first) {
            std::size_t colon = line.find(':');
            if (colon != std::string::npos &&
                connection_headers.count(lower(trim(line.substr(0, colon)))))
                continue;
        }
        first = false;
        out += line + "\r\n";
    }
    if (connection_value) out += std::string("Connection: ") + connection_value + "\r\n";
    out += "\r\n";
    return out;
}