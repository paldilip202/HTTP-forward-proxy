#include "socket.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <utility>

static std::runtime_error sys_error(const std::string& what) {
    return std::runtime_error(what + ": " + std::strerror(errno));
}

// Connects `fd` to `addr`, giving up after `timeout`.
// Returns 0 on success, otherwise an errno value (ETIMEDOUT if it took too long).
static int connect_with_timeout(int fd, const sockaddr* addr, socklen_t len,
                                std::chrono::seconds timeout) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return errno;

    int result = 0;
    if (::connect(fd, addr, len) < 0) {
        if (errno != EINPROGRESS) {
            result = errno;
        } else {  // the connection is being set up: wait until it finishes or time runs out
            const int timeout_ms = timeout.count() > 0 ? static_cast<int>(timeout.count() * 1000) : -1;
            pollfd pfd{fd, POLLOUT, 0};
            int ready;
            do {
                ready = ::poll(&pfd, 1, timeout_ms);
            } while (ready < 0 && errno == EINTR);

            if (ready == 0) {
                result = ETIMEDOUT;
            } else if (ready < 0) {
                result = errno;
            } else {
                int err = 0;
                socklen_t errlen = sizeof(err);
                result = (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &errlen) < 0) ? errno : err;
            }
        }
    }
    ::fcntl(fd, F_SETFL, flags);  // back to normal blocking mode
    return result;
}

Socket::~Socket() { reset(); }

Socket::Socket(Socket&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}

Socket& Socket::operator=(Socket&& other) noexcept {
    if (this != &other) {
        reset();
        fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
}

void Socket::reset() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

Socket Socket::listen_on(int port, int backlog) {
    Socket s(::socket(AF_INET, SOCK_STREAM, 0));
    if (!s.valid()) throw sys_error("socket");

    int yes = 1;
    ::setsockopt(s.fd(), SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<std::uint16_t>(port));

    if (::bind(s.fd(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0)
        throw sys_error("bind");
    if (::listen(s.fd(), backlog) < 0) throw sys_error("listen");
    return s;
}

Socket Socket::connect_to(const std::string& host, int port, std::chrono::seconds timeout) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;      // IPv4 or IPv6
    hints.ai_socktype = SOCK_STREAM;  // TCP

    addrinfo* res = nullptr;
    int rc = ::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res);
    if (rc != 0) throw std::runtime_error("getaddrinfo: " + std::string(::gai_strerror(rc)));
    std::unique_ptr<addrinfo, decltype(&::freeaddrinfo)> guard(res, ::freeaddrinfo);

    int last_error = 0;
    for (addrinfo* p = res; p != nullptr; p = p->ai_next) {  // try each address until one works
        Socket s(::socket(p->ai_family, p->ai_socktype, p->ai_protocol));
        if (!s.valid()) {
            last_error = errno;
            continue;
        }
        int err = connect_with_timeout(s.fd(), p->ai_addr, p->ai_addrlen, timeout);
        if (err == 0) return s;
        last_error = err;
    }
    if (last_error == ETIMEDOUT) throw TimeoutError("connect to " + host + ": timed out");
    errno = last_error;
    throw sys_error("connect to " + host);
}

Socket Socket::accept_client() const {
    int cfd = ::accept(fd_, nullptr, nullptr);
    if (cfd < 0) throw sys_error("accept");
    return Socket(cfd);
}

std::string Socket::read_until(const std::string& marker, std::size_t max_bytes) const {
    std::string data;
    char buf[4096];
    while (data.size() < max_bytes && data.find(marker) == std::string::npos) {
        std::size_t n = read_some(buf, sizeof(buf));
        if (n == 0) break;  // the other side closed the connection
        data.append(buf, n);
    }
    return data;
}

std::size_t Socket::read_some(char* buf, std::size_t cap) const {
    while (true) {
        ssize_t n = ::recv(fd_, buf, cap, 0);
        if (n >= 0) return static_cast<std::size_t>(n);
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) throw TimeoutError("recv timed out");
        throw sys_error("recv");
    }
}

void Socket::send_all(const std::string& data) const { send_all(data.data(), data.size()); }

void Socket::send_all(const char* data, std::size_t len) const {
    std::size_t sent = 0;
    while (sent < len) {
        ssize_t n = ::send(fd_, data + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) throw TimeoutError("send timed out");
            throw sys_error("send");
        }
        sent += static_cast<std::size_t>(n);
    }
}

void Socket::set_timeouts(std::chrono::seconds recv_timeout, std::chrono::seconds send_timeout) const {
    timeval rv{};
    rv.tv_sec = static_cast<time_t>(recv_timeout.count());
    timeval sv{};
    sv.tv_sec = static_cast<time_t>(send_timeout.count());
    ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &rv, sizeof(rv));
    ::setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &sv, sizeof(sv));
}