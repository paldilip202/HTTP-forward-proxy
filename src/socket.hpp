#pragma once
#include <cstddef>
#include <string>

// Owns one file descriptor (a socket). Closes it automatically when destroyed.
class Socket {
public:
    Socket() = default;
    explicit Socket(int fd) : fd_(fd) {}
    ~Socket();

    Socket(const Socket&) = delete;             // no copying: two owners would double-close
    Socket& operator=(const Socket&) = delete;
    Socket(Socket&& other) noexcept;            // moving transfers ownership
    Socket& operator=(Socket&& other) noexcept;

    bool valid() const { return fd_ >= 0; }
    int fd() const { return fd_; }

    static Socket listen_on(int port, int backlog = 128);               // throws std::runtime_error
    static Socket connect_to(const std::string& host, int port);        // throws std::runtime_error
    Socket accept_client() const;                                       // throws on error
    std::string read_until(const std::string& marker, std::size_t max_bytes) const;
    std::size_t read_some(char* buf, std::size_t cap) const;            // returns 0 on EOF
    void send_all(const std::string& data) const;
    void send_all(const char* data, std::size_t len) const;

private:
    void reset();
    int fd_ = -1;
};