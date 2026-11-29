#include <sys/socket.h>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

#include "tunnel.hpp"

static int failures = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::cerr << "FAIL line " << __LINE__ << ": " #cond << "\n"; \
            ++failures;                                                  \
        }                                                                \
    } while (0)

// Two connected sockets: whatever one end sends, the other end receives.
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

    {   // bytes flow both ways, and hanging up on both ends finishes the tunnel
        Socket client_test, client_proxy, upstream_proxy, upstream_test;
        make_pair(client_test, client_proxy);
        make_pair(upstream_proxy, upstream_test);

        TunnelStats stats;
        std::thread t([&] { stats = relay(client_proxy, upstream_proxy, seconds(5)); });

        client_test.send_all("ping");
        CHECK(upstream_test.read_until("ping", 100) == "ping");
        upstream_test.send_all("pong!");
        CHECK(client_test.read_until("pong!", 100) == "pong!");

        client_test = Socket();  // both ends hang up
        upstream_test = Socket();
        t.join();
        CHECK(stats.client_to_upstream == 4);
        CHECK(stats.upstream_to_client == 5);
    }
    {   // half-close: the client finishes sending, but the upstream can still answer
        Socket client_test, client_proxy, upstream_proxy, upstream_test;
        make_pair(client_test, client_proxy);
        make_pair(upstream_proxy, upstream_test);

        TunnelStats stats;
        std::thread t([&] { stats = relay(client_proxy, upstream_proxy, seconds(5)); });

        client_test.send_all("request");
        ::shutdown(client_test.fd(), SHUT_WR);  // "I am done sending"
        CHECK(upstream_test.read_until("request", 100) == "request");
        upstream_test.send_all("reply");        // the reply must still get through
        CHECK(client_test.read_until("reply", 100) == "reply");

        upstream_test = Socket();
        client_test = Socket();
        t.join();
        CHECK(stats.client_to_upstream == 7);
        CHECK(stats.upstream_to_client == 5);
    }
    {   // an idle tunnel is closed after the timeout
        Socket client_test, client_proxy, upstream_proxy, upstream_test;
        make_pair(client_test, client_proxy);
        make_pair(upstream_proxy, upstream_test);

        auto start = std::chrono::steady_clock::now();
        TunnelStats stats = relay(client_proxy, upstream_proxy, seconds(1));
        auto elapsed = std::chrono::steady_clock::now() - start;
        CHECK(elapsed >= std::chrono::milliseconds(900));
        CHECK(elapsed < seconds(4));
        CHECK(stats.client_to_upstream == 0 && stats.upstream_to_client == 0);
    }

    if (failures == 0) std::cout << "all checks passed\n";
    return failures == 0 ? 0 : 1;
}