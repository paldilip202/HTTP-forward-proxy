#pragma once
#include <chrono>
#include <cstddef>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

// Thread-safe LRU cache with a byte budget and per-entry expiry. Operations are O(1) on average.
class LruCache {
public:
    using Clock = std::chrono::steady_clock;
    using NowFn = std::function<Clock::time_point()>;

    // `now` can be replaced in tests to control time.
    LruCache(std::size_t max_total_bytes, std::size_t max_entry_bytes,
             NowFn now = [] { return Clock::now(); });

    // Returns the cached value, or nullptr on a miss or if the entry has expired.
    std::shared_ptr<const std::string> get(const std::string& key);

    // Stores the value for `ttl` (default 1 hour). Returns false if the entry is too big.
    bool put(const std::string& key, std::string value,
             std::chrono::seconds ttl = std::chrono::hours(1));
    
    // Removes an entry. Returns false if it was not there.
    bool erase(const std::string& key);         

    std::size_t size_bytes() const;
    std::size_t entry_count() const;
    std::size_t hits() const;
    std::size_t misses() const;

private:
    struct Node {
        std::string key;
        std::shared_ptr<const std::string> value;
        std::size_t cost;  // key.size() + value size
        Clock::time_point expires;
    };
    using List = std::list<Node>;

    mutable std::mutex mu_;
    List order_;  // front = most recently used, back = next to evict
    std::unordered_map<std::string, List::iterator> index_;
    std::size_t total_ = 0;
    const std::size_t max_total_;
    const std::size_t max_entry_;
    NowFn now_;
    std::size_t hits_ = 0;
    std::size_t misses_ = 0;
};