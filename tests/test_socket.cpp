#include <sys/socket.h>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>

#include "socket.hpp"

static int failures = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::cerr << "FAIL line " << __LINE__ << ": " #cond << "\n"; \
            ++failures;                                                  \
        }                                                                \
    } while (0)

static void make_pair(Socket& a, Socket& b) {
    int fds[2];
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
        std::cerr << "socketpair failed\n";
        std::exit(2);
    }
    a = Socket(fds[0]);
    b = Socket(fds[1]);
}

int main() {
    using std::chrono::seconds;
    using Clock = std::chrono::steady_clock;

    {   // binary data, including NUL bytes, survives a round trip
        Socket a, b;
        make_pair(a, b);
        const std::string data("ab\0cd", 5);
        a.send_all(data);
        char buf[16];
        std::size_t n = b.read_some(buf, sizeof(buf));
        CHECK(n == 5);
        CHECK(std::string(buf, n) == data);
    }
    {   // read_until stops at the marker, and returns early at end-of-stream
        Socket a, b;
        make_pair(a, b);
        a.send_all("GET / HTTP/1.1\r\n\r\n");
        CHECK(b.read_until("\r\n\r\n", 1024) == "GET / HTTP/1.1\r\n\r\n");
        a = Socket();  // hang up
        CHECK(b.read_until("\r\n\r\n", 1024).empty());
    }
    {   // a read that waits too long throws TimeoutError
        Socket a, b;
        make_pair(a, b);
        b.set_timeouts(seconds(1), seconds(1));
        auto start = Clock::now();
        bool timed_out = false;
        char buf[16];
        try {
            b.read_some(buf, sizeof(buf));
        } catch (const TimeoutError&) {
            timed_out = true;
        }
        auto elapsed = Clock::now() - start;
        CHECK(timed_out);
        CHECK(elapsed >= std::chrono::milliseconds(900) && elapsed < seconds(4));
    }
    {   // connecting to a listener whose queue is full times out instead of hanging
        // (Linux drops new connections when the queue is full; port 19877 must be free)
        const int port = 19877;
        Socket listener = Socket::listen_on(port, 0);  // backlog 0: room for one waiting connection
        Socket filler = Socket::connect_to("127.0.0.1", port, seconds(2));  // takes that one slot
        auto start = Clock::now();
        bool timed_out = false;
        try {
            Socket s = Socket::connect_to("127.0.0.1", port, seconds(1));
        } catch (const TimeoutError&) {
            timed_out = true;
        }
        auto elapsed = Clock::now() - start;
        CHECK(timed_out);
        CHECK(elapsed >= std::chrono::milliseconds(900) && elapsed < seconds(4));
    }
    {   // connecting to a closed port fails fast with an ordinary error, not a timeout
        bool refused = false;
        try {
            Socket s = Socket::connect_to("127.0.0.1", 19878, seconds(1));
        } catch (const TimeoutError&) {
        } catch (const std::exception&) {
            refused = true;
        }
        CHECK(refused);
    }

    if (failures == 0) std::cout << "all checks passed\n";
    return failures == 0 ? 0 : 1;
}