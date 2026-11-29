#include "tunnel.hpp"

#include <poll.h>
#include <sys/socket.h>

#include <cerrno>
#include <exception>

namespace {

constexpr short kReady = POLLIN | POLLHUP | POLLERR;

// Moves one chunk from `from` to `to`. Returns false when `from` has finished (EOF).
bool pump(const Socket& from, const Socket& to, std::size_t& counter) {
    char buf[16 * 1024];
    std::size_t n = from.read_some(buf, sizeof(buf));
    if (n == 0) return false;
    to.send_all(buf, n);
    counter += n;
    return true;
}

}  // namespace

TunnelStats relay(const Socket& client, const Socket& upstream, std::chrono::seconds idle_timeout) {
    TunnelStats stats;
    bool client_open = true;    // can we still read from the client?
    bool upstream_open = true;  // can we still read from the upstream?
    const int timeout_ms = static_cast<int>(idle_timeout.count() * 1000);

    try {
        while (client_open || upstream_open) {
            pollfd fds[2] = {{client.fd(), POLLIN, 0}, {upstream.fd(), POLLIN, 0}};
            if (!client_open) fds[0].fd = -1;  // poll() ignores negative descriptors
            if (!upstream_open) fds[1].fd = -1;

            int ready = ::poll(fds, 2, timeout_ms);
            if (ready < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (ready == 0) break;  // idle for too long

            if (fds[0].revents & kReady) {
                if (!pump(client, upstream, stats.client_to_upstream)) {
                    client_open = false;
                    ::shutdown(upstream.fd(), SHUT_WR);  // "the client has nothing more to say"
                }
            }
            if (fds[1].revents & kReady) {
                if (!pump(upstream, client, stats.upstream_to_client)) {
                    upstream_open = false;
                    ::shutdown(client.fd(), SHUT_WR);
                }
            }
        }
    } catch (const std::exception&) {
        // a connection was reset or a send failed: the tunnel is over
    }
    return stats;
}