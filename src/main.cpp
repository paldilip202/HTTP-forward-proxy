#include <sys/socket.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>

#include "cache_policy.hpp"
#include "http_request.hpp"
#include "lru_cache.hpp"
#include "socket.hpp"
#include "thread_pool.hpp"
#include "tunnel.hpp"

namespace {

constexpr std::size_t kCacheBytes = 64u * 1024 * 1024;     // total cache budget
constexpr std::size_t kMaxEntryBytes = 10u * 1024 * 1024;  // biggest single response we keep
constexpr std::size_t kMaxHeaderBytes = 16 * 1024;         // biggest request line + headers we accept
constexpr std::chrono::seconds kMaxTtl{3600};              // never keep anything longer than this

struct Settings {
    std::chrono::seconds default_ttl{60};
    std::chrono::seconds tunnel_idle{60};
    std::chrono::seconds client_timeout{15};    // client must send its request within this
    std::chrono::seconds connect_timeout{5};    // connecting to a website
    std::chrono::seconds upstream_timeout{30};  // website silent for this long
    std::size_t max_body = 8u * 1024 * 1024;    // biggest request body we forward
    std::set<int> connect_ports{443};           // CONNECT tunnels are only allowed to these ports
};

std::mutex g_log_mu;  // keeps log lines from different threads from mixing
void log_line(const std::string& line) {
    std::lock_guard<std::mutex> lock(g_log_mu);
    std::cout << line << std::endl;
}

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Politely end a conversation: say "no more data from me", then read and discard whatever
// the client still sends (up to a limit). Closing with unread data would reset the
// connection and could destroy our reply before the client has read it.
void finish_reply(const Socket& client) {
    try {
        ::shutdown(client.fd(), SHUT_WR);
        client.set_timeouts(std::chrono::seconds(1), std::chrono::seconds(1));
        char buf[4096];
        std::size_t total = 0;
        while (total < 64 * 1024) {
            std::size_t n = client.read_some(buf, sizeof(buf));
            if (n == 0) break;
            total += n;
        }
    } catch (const std::exception&) {
    }
}

// Best effort: if the client is already gone there is nobody to tell.
void send_status(const Socket& client, const std::string& status_line, bool linger = true) {
    try {
        client.send_all("HTTP/1.1 " + status_line +
                        "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    } catch (const std::exception&) {
        return;
    }
    if (linger) finish_reply(client);
}

// "443,9100" -> {443, 9100}. Invalid entries are ignored.
std::set<int> parse_ports(const char* text) {
    std::set<int> ports;
    std::stringstream ss(text);
    std::string item;
    while (std::getline(ss, item, ',')) {
        int p = std::atoi(item.c_str());
        if (p >= 1 && p <= 65535) ports.insert(p);
    }
    return ports;
}

int env_int(const char* name, int fallback) {
    const char* value = std::getenv(name);
    return value ? std::atoi(value) : fallback;
}

bool is_supported_method(const std::string& m) {
    static const std::set<std::string> ok = {"GET", "HEAD", "POST", "PUT", "PATCH", "DELETE", "OPTIONS"};
    return ok.count(m) > 0;
}

// Methods that change data on the server: a cached copy of the page may now be out of date.
bool is_unsafe_method(const std::string& m) {
    return m == "POST" || m == "PUT" || m == "PATCH" || m == "DELETE";
}

void handle_connect(const Socket& client, const HttpRequest& req, const std::string& leftover,
                    const Settings& settings) {
    const std::string target = req.host + ":" + std::to_string(req.port);

    if (!settings.connect_ports.count(req.port)) {
        log_line("DENY CONNECT " + target + " (port not allowed)");
        send_status(client, "403 Forbidden");
        return;
    }

    Socket upstream;
    try {
        upstream = Socket::connect_to(req.host, req.port, settings.connect_timeout);
    } catch (const TimeoutError& e) {
        log_line(std::string("TIMEOUT ") + e.what());
        send_status(client, "504 Gateway Timeout");
        return;
    } catch (const std::exception& e) {
        log_line(std::string("upstream: ") + e.what());
        send_status(client, "502 Bad Gateway");
        return;
    }
    // Reads wait for poll() inside relay(); the send timeout stops a stuck peer from blocking us.
    upstream.set_timeouts(std::chrono::seconds(0), settings.upstream_timeout);

    client.send_all("HTTP/1.1 200 Connection Established\r\n\r\n");
    if (!leftover.empty()) upstream.send_all(leftover);  // bytes sent right behind the CONNECT

    TunnelStats stats = relay(client, upstream, settings.tunnel_idle);
    log_line("TUNNEL " + target + " (up " +
             std::to_string(stats.client_to_upstream + leftover.size()) + " bytes, down " +
             std::to_string(stats.upstream_to_client) + " bytes)");
}

void handle_client(Socket client, LruCache& cache, const Settings& settings) {
    client.set_timeouts(settings.client_timeout, settings.client_timeout);

    // 1) read the request line and headers
    std::string raw;
    try {
        raw = client.read_until("\r\n\r\n", kMaxHeaderBytes);
    } catch (const TimeoutError&) {
        log_line("TIMEOUT client sent no complete request");
        send_status(client, "408 Request Timeout");
        return;
    }

    auto req = parse_request(raw);
    if (!req) {
        log_line("BAD  request");
        send_status(client, "400 Bad Request");
        return;
    }
    const std::string already = raw.substr(raw.find("\r\n\r\n") + 4);  // bytes that arrived behind the headers

    if (req->method == "CONNECT") {
        handle_connect(client, *req, already, settings);
        return;
    }
    if (!is_supported_method(req->method)) {
        send_status(client, "501 Not Implemented");
        return;
    }
    if (req->headers.count("transfer-encoding")) {
        log_line("NOPE chunked request bodies are not supported");
        send_status(client, "501 Not Implemented");
        return;
    }

    // 2) read the request body, if there is one
    auto length = request_body_length(*req);
    if (!length) {
        log_line("BAD  Content-Length");
        send_status(client, "400 Bad Request");
        return;
    }
    if (*length > settings.max_body) {
        log_line("BIG  request body of " + std::to_string(*length) + " bytes");
        send_status(client, "413 Payload Too Large");
        return;
    }
    std::string body = already.substr(0, std::min(*length, already.size()));
    if (body.size() < *length) {
        try {
            auto expect = req->headers.find("expect");
            if (expect != req->headers.end() && to_lower(expect->second) == "100-continue")
                client.send_all("HTTP/1.1 100 Continue\r\n\r\n");  // "go ahead and send the body"
            char buf[4096];
            while (body.size() < *length) {
                std::size_t want = std::min(sizeof(buf), *length - body.size());
                std::size_t n = client.read_some(buf, want);
                if (n == 0) throw std::runtime_error("client closed before sending the whole body");
                body.append(buf, n);
            }
        } catch (const TimeoutError&) {
            log_line("TIMEOUT reading request body");
            send_status(client, "408 Request Timeout");
            return;
        } catch (const std::exception& e) {
            log_line(std::string("BAD  body: ") + e.what());
            send_status(client, "400 Bad Request");
            return;
        }
    }

    const bool is_get = (req->method == "GET");
    const std::string target = req->host + ":" + std::to_string(req->port) + req->path;
    const std::string key = cache_key(*req);  // "METHOD host:port/path"

    if (is_get) {
        if (auto hit = cache.get(key)) {  // fresh cache hit: no upstream connection needed
            client.send_all(*hit);
            log_line("HIT  " + key + " (" + std::to_string(hit->size()) + " bytes)");
            return;
        }
    }

    // 3) connect to the website
    Socket upstream;
    try {
        upstream = Socket::connect_to(req->host, req->port, settings.connect_timeout);
    } catch (const TimeoutError& e) {
        log_line(std::string("TIMEOUT ") + e.what());
        send_status(client, "504 Gateway Timeout");
        return;
    } catch (const std::exception& e) {
        log_line(std::string("upstream: ") + e.what());
        send_status(client, "502 Bad Gateway");
        return;
    }
    upstream.set_timeouts(settings.upstream_timeout, settings.upstream_timeout);

    // After a request that changes data (even one that failed halfway), the cached GET for the
    // same URL may be stale, so we drop it. Returns true if an entry was removed.
    auto invalidate = [&]() -> bool {
        if (!is_unsafe_method(req->method)) return false;
        HttpRequest as_get = *req;
        as_get.method = "GET";
        return cache.erase(cache_key(as_get));
    };

    // 4) forward the request and stream the response back
    std::string copy;  // our copy of the response; only GET responses are ever kept
    bool keep_copy = is_get;
    bool sent_any = false;  // did we already send part of the response to the client?
    try {
        upstream.send_all(build_upstream_request(*req));
        if (!body.empty()) upstream.send_all(body);

        char buf[4096];
        while (true) {
            std::size_t n = upstream.read_some(buf, sizeof(buf));
            if (n == 0) break;  // upstream closed: the response is complete
            client.send_all(buf, n);
            sent_any = true;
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
    } catch (const TimeoutError&) {
        invalidate();
        log_line("TIMEOUT upstream " + target);
        if (!sent_any) send_status(client, "504 Gateway Timeout");
        return;  // an incomplete response is never cached
    } catch (const std::exception& e) {
        invalidate();
        log_line("ERROR " + target + ": " + e.what());
        if (!sent_any) send_status(client, "502 Bad Gateway");
        return;
    }

    const bool removed = invalidate();
    if (!is_get) {
        log_line("FWD  " + req->method + " " + target + (removed ? " (cache entry removed)" : ""));
        return;
    }

    std::string outcome = "not cached: too large";
    if (keep_copy) {
        CacheDecision d = decide_cache(*req, copy, settings.default_ttl, kMaxTtl);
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
// environment (all optional):
//   PROXY_CONNECT_PORTS="443,9100"   ports CONNECT may tunnel to (default 443)
//   PROXY_CLIENT_TIMEOUT / PROXY_CONNECT_TIMEOUT / PROXY_UPSTREAM_TIMEOUT   seconds
//   PROXY_MAX_BODY                   biggest request body in bytes
int main(int argc, char* argv[]) {
    int port = arg_or(argc, argv, 1, 8080);
    std::size_t workers = static_cast<std::size_t>(std::max(1, arg_or(argc, argv, 2, 8)));
    std::size_t queue = static_cast<std::size_t>(std::max(1, arg_or(argc, argv, 3, 64)));

    Settings settings;
    settings.default_ttl = std::chrono::seconds(std::max(1, arg_or(argc, argv, 4, 60)));
    if (const char* ports = std::getenv("PROXY_CONNECT_PORTS"))
        settings.connect_ports = parse_ports(ports);
    settings.client_timeout = std::chrono::seconds(std::max(1, env_int("PROXY_CLIENT_TIMEOUT", 15)));
    settings.connect_timeout = std::chrono::seconds(std::max(1, env_int("PROXY_CONNECT_TIMEOUT", 5)));
    settings.upstream_timeout = std::chrono::seconds(std::max(1, env_int("PROXY_UPSTREAM_TIMEOUT", 30)));
    settings.max_body = static_cast<std::size_t>(std::max(0, env_int("PROXY_MAX_BODY", 8 * 1024 * 1024)));

    try {
        Socket server = Socket::listen_on(port);
        LruCache cache(kCacheBytes, kMaxEntryBytes);  // declared before the pool: destroyed after it
        ThreadPool pool(workers, queue, [&cache, &settings](Socket client) {
            handle_client(std::move(client), cache, settings);
        });

        std::string ports_text;
        for (int p : settings.connect_ports) ports_text += (ports_text.empty() ? "" : ",") + std::to_string(p);
        log_line("listening on port " + std::to_string(port) + ", workers=" +
                 std::to_string(workers) + ", queue=" + std::to_string(queue) +
                 ", default ttl=" + std::to_string(settings.default_ttl.count()) +
                 "s, timeouts client/connect/upstream=" +
                 std::to_string(settings.client_timeout.count()) + "/" +
                 std::to_string(settings.connect_timeout.count()) + "/" +
                 std::to_string(settings.upstream_timeout.count()) + "s, max body=" +
                 std::to_string(settings.max_body) + ", connect ports=" + ports_text +
                 " (Ctrl+C to stop)");

        while (true) {
            try {
                Socket client = server.accept_client();
                if (!pool.try_submit(client)) {  // queue full: shed load instead of piling up
                    log_line("REJECT 503 (queue full)");
                    send_status(client, "503 Service Unavailable", /*linger=*/false);  // never stall the accept loop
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