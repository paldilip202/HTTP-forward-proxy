#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <utility>

#include "socket.hpp"

// Test helper: waits N seconds, then answers every request with a tiny 200 response.
// usage: slow_server [port] [delay_seconds] ["Extra-Header: value"]
int main(int argc, char* argv[]) {
    int port = (argc > 1) ? std::atoi(argv[1]) : 9000;
    int delay = (argc > 2) ? std::atoi(argv[2]) : 3;
    std::string extra = (argc > 3) ? std::string(argv[3]) + "\r\n" : "";
    try {
        Socket server = Socket::listen_on(port);
        std::cout << "slow server on port " << port << ", delay " << delay << "s" << std::endl;
        while (true) {
            Socket client = server.accept_client();
            std::thread([c = std::move(client), delay, extra]() mutable {
                try {
                    c.read_until("\r\n\r\n", 16 * 1024);
                    std::this_thread::sleep_for(std::chrono::seconds(delay));
                    const std::string body = "slow ok\n";
                    c.send_all("HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) +
                               "\r\n" + extra + "Connection: close\r\n\r\n" + body);
                } catch (const std::exception&) {
                }
            }).detach();
        }
    } catch (const std::exception& e) {
        std::cerr << "fatal: " << e.what() << std::endl;
        return 1;
    }
}