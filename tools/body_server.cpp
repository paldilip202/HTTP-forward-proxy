#include <cctype>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <utility>

#include "socket.hpp"

namespace {
std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
}  // namespace

// Test helper: answers every request with "<METHOD> <path> got <N> bytes: <body>".
// Special paths: /nolen answers without Content-Length (the end is signalled by closing),
//                /short promises 100 bytes but sends only a few, then closes.
int main(int argc, char* argv[]) {
    int port = (argc > 1) ? std::atoi(argv[1]) : 9200;
    try {
        Socket server = Socket::listen_on(port);
        std::cout << "body server on port " << port << std::endl;
        while (true) {
            Socket client = server.accept_client();
            std::thread([c = std::move(client)]() mutable {
                try {
                    std::string raw = c.read_until("\r\n\r\n", 16 * 1024);
                    std::size_t head_end = raw.find("\r\n\r\n");
                    if (head_end == std::string::npos) return;
                    std::string head = raw.substr(0, head_end);
                    std::string body = raw.substr(head_end + 4);

                    std::size_t want = 0;
                    std::size_t pos = lower(head).find("\r\ncontent-length:");
                    if (pos != std::string::npos)
                        want = static_cast<std::size_t>(std::atoll(head.c_str() + pos + 17));
                    char buf[4096];
                    while (body.size() < want) {
                        std::size_t n = c.read_some(buf, sizeof(buf));
                        if (n == 0) break;
                        body.append(buf, n);
                    }

                    std::string method_path = head.substr(0, head.find(" HTTP/"));
                    std::string reply = method_path + " got " + std::to_string(body.size()) +
                                        " bytes: " + body.substr(0, 100) + "\n";

                    if (method_path.find(" /short") != std::string::npos) {
                        c.send_all("HTTP/1.1 200 OK\r\nContent-Length: 100\r\n"
                                   "Connection: close\r\n\r\nshort\n");
                    } else if (method_path.find(" /nolen") != std::string::npos) {
                        c.send_all("HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n" + reply);
                    } else {
                        c.send_all("HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(reply.size()) +
                                   "\r\nConnection: close\r\n\r\n" + reply);
                    }
                } catch (const std::exception&) {
                }
            }).detach();
        }
    } catch (const std::exception& e) {
        std::cerr << "fatal: " << e.what() << std::endl;
        return 1;
    }
}