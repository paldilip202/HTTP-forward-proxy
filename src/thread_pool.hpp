#pragma once
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "socket.hpp"

// A fixed set of worker threads fed by a bounded queue of accepted connections.
class ThreadPool {
public:
    using Handler = std::function<void(Socket)>;

    ThreadPool(std::size_t workers, std::size_t max_queue, Handler handler);
    ~ThreadPool();  // finishes the queued connections, then joins every worker

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    // Takes the connection if there is room. If the queue is full, returns false
    // and leaves `s` untouched so the caller can still answer it (e.g. with a 503).
    bool try_submit(Socket& s);

private:
    void worker_loop();

    const std::size_t max_queue_;
    Handler handler_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Socket> queue_;
    bool stop_ = false;
    std::vector<std::thread> threads_;
};