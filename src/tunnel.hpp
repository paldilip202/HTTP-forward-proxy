#pragma once
#include <chrono>
#include <cstddef>

#include "socket.hpp"

struct TunnelStats {
    std::size_t client_to_upstream = 0;
    std::size_t upstream_to_client = 0;
};

// Blindly copies bytes both ways (this is what an HTTPS tunnel is). Returns when both
// directions have finished, a connection breaks, or nothing moved for `idle_timeout`.
TunnelStats relay(const Socket& client, const Socket& upstream, std::chrono::seconds idle_timeout);