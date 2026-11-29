#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <utility>

#include "socket.hpp"

// Test helper: reads one line, answers "echo: <line>", then closes the connection.
int main(int argc, char* argv[]) {
    int port = (argc > 1) ? std::atoi(argv[1]) : 9100;
    try {
        Socket server = Socket::listen_on(port);
        std::cout << "echo server on port " << port << std::endl;
        while (true) {
            Socket client = server.accept_client();
            std::thread([c = std::move(client)]() mutable {
                try {
                    std::string line = c.read_until("\n", 4096);
                    c.send_all("echo: " + line);
                } catch (const std::exception&) {
                }
            }).detach();
        }
    } catch (const std::exception& e) {
        std::cerr << "fatal: " << e.what() << std::endl;
        return 1;
    }
}