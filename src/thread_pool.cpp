#include "thread_pool.hpp"

#include <iostream>
#include <utility>

ThreadPool::ThreadPool(std::size_t workers, std::size_t max_queue, Handler handler)
    : max_queue_(max_queue), handler_(std::move(handler)) {
    threads_.reserve(workers);
    for (std::size_t i = 0; i < workers; ++i)
        threads_.emplace_back([this] { worker_loop(); });
}

ThreadPool::~ThreadPool() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    for (auto& t : threads_) t.join();
}

bool ThreadPool::try_submit(Socket& s) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stop_ || queue_.size() >= max_queue_) return false;
        queue_.push_back(std::move(s));
    }
    cv_.notify_one();
    return true;
}

void ThreadPool::worker_loop() {
    while (true) {
        Socket s;
        {
            std::unique_lock<std::mutex> lock(mu_);
            cv_.wait(lock, [this] { return stop_ || !queue_.empty(); });
            if (queue_.empty()) return;  // stopping and nothing left to do
            s = std::move(queue_.front());
            queue_.pop_front();
        }
        try {
            handler_(std::move(s));  // runs outside the lock, so workers work in parallel
        } catch (const std::exception& e) {
            std::cerr << "worker: " << e.what() << std::endl;
        } catch (...) {
            std::cerr << "worker: unknown error" << std::endl;
        }
    }
}