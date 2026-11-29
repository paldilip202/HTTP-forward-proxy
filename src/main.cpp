#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

#include "cache_policy.hpp"
#include "http_request.hpp"
#include "lru_cache.hpp"
#include "socket.hpp"
#include "thread_pool.hpp"

namespace {

constexpr std::size_t kCacheBytes = 64u * 1024 * 1024;     // total cache budget
constexpr std::size_t kMaxEntryBytes = 10u * 1024 * 1024;  // biggest single response we keep
constexpr std::chrono::seconds kMaxTtl{3600};              // never keep anything longer than this

std::mutex g_log_mu;  // keeps log lines from different threads from mixing
void log_line(const std::string& line) {
    std::lock_guard<std::mutex> lock(g_log_mu);
    std::cout << line << std::endl;
}

void send_status(const Socket& client, const std::string& status_line) {
    client.send_all("HTTP/1.1 " + status_line +
                    "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
}

void handle_client(Socket client, LruCache& cache, std::chrono::seconds default_ttl) {
    std::string raw = client.read_until("\r\n\r\n", 16 * 1024);

    auto req = parse_request(raw);
    if (!req) {
        log_line("BAD  request");
        send_status(client, "400 Bad Request");
        return;
    }
    if (req->method != "GET") {  // POST and CONNECT come in a later phase
        send_status(client, "501 Not Implemented");
        return;
    }

    const std::string key = cache_key(*req);
    if (auto hit = cache.get(key)) {  // fresh cache hit: no upstream connection needed
        client.send_all(*hit);
        log_line("HIT  " + key + " (" + std::to_string(hit->size()) + " bytes)");
        return;
    }

    Socket upstream;
    try {
        upstream = Socket::connect_to(req->host, req->port);
    } catch (const std::exception& e) {
        log_line(std::string("upstream: ") + e.what());
        send_status(client, "502 Bad Gateway");
        return;
    }
    upstream.send_all(build_upstream_request(*req));

    std::string copy;  // our copy of the response, kept only while it stays small enough
    bool keep_copy = true;
    char buf[4096];
    while (true) {
        std::size_t n = upstream.read_some(buf, sizeof(buf));
        if (n == 0) break;        // upstream closed: the response is complete
        client.send_all(buf, n);  // always stream to the browser right away
        if (keep_copy) {
            if (copy.size() + n > kMaxEntryBytes) {  // too big to cache: stop buffering
                keep_copy = false;
                copy.clear();
                copy.shrink_to_fit();
            } else {
                copy.append(buf, n);
            }
        }
    }

    std::string outcome = "not cached: too large";
    if (keep_copy) {
        CacheDecision d = decide_cache(*req, copy, default_ttl, kMaxTtl);
        if (!d.cacheable) {
            outcome = "not cached: " + d.reason;
        } else if (cache.put(key, std::move(copy), d.ttl)) {
            outcome = "cached, ttl " + std::to_string(d.ttl.count()) + "s";
        }
    }
    log_line("MISS " + key + " (" + outcome + ")");
}

int arg_or(int argc, char* argv[], int index, int fallback) {
    return (argc > index) ? std::atoi(argv[index]) : fallback;
}

}  // namespace

// usage: proxy [port] [workers] [queue] [default_ttl_seconds]
int main(int argc, char* argv[]) {
    int port = arg_or(argc, argv, 1, 8080);
    std::size_t workers = static_cast<std::size_t>(std::max(1, arg_or(argc, argv, 2, 8)));
    std::size_t queue = static_cast<std::size_t>(std::max(1, arg_or(argc, argv, 3, 64)));
    std::chrono::seconds default_ttl(std::max(1, arg_or(argc, argv, 4, 60)));

    try {
        Socket server = Socket::listen_on(port);
        LruCache cache(kCacheBytes, kMaxEntryBytes);  // declared before the pool: destroyed after it
        ThreadPool pool(workers, queue, [&cache, default_ttl](Socket client) {
            handle_client(std::move(client), cache, default_ttl);
        });
        log_line("listening on port " + std::to_string(port) + ", workers=" +
                 std::to_string(workers) + ", queue=" + std::to_string(queue) +
                 ", default ttl=" + std::to_string(default_ttl.count()) + "s (Ctrl+C to stop)");

        while (true) {
            try {
                Socket client = server.accept_client();
                if (!pool.try_submit(client)) {  // queue full: shed load instead of piling up
                    log_line("REJECT 503 (queue full)");
                    send_status(client, "503 Service Unavailable");
                }
            } catch (const std::exception& e) {
                log_line(std::string("accept/reject error: ") + e.what());
                std::this_thread::sleep_for(std::chrono::milliseconds(100));  // avoid a hot loop
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "fatal: " << e.what() << std::endl;
        return 1;
    }
}