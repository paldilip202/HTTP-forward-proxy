#include "lru_cache.hpp"

#include <utility>

LruCache::LruCache(std::size_t max_total_bytes, std::size_t max_entry_bytes, NowFn now)
    : max_total_(max_total_bytes), max_entry_(max_entry_bytes), now_(std::move(now)) {}

std::shared_ptr<const std::string> LruCache::get(const std::string& key) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = index_.find(key);
    if (it == index_.end()) {
        ++misses_;
        return nullptr;
    }
    if (now_() >= it->second->expires) {  // stale: drop it and report a miss
        total_ -= it->second->cost;
        order_.erase(it->second);
        index_.erase(it);
        ++misses_;
        return nullptr;
    }
    order_.splice(order_.begin(), order_, it->second);  // move to the front, O(1)
    ++hits_;
    return it->second->value;
}

bool LruCache::put(const std::string& key, std::string value, std::chrono::seconds ttl) {
    const std::size_t cost = key.size() + value.size();
    if (cost > max_entry_ || cost > max_total_) return false;
    auto data = std::make_shared<const std::string>(std::move(value));

    std::lock_guard<std::mutex> lock(mu_);
    const Clock::time_point expires = now_() + ttl;

    auto it = index_.find(key);
    if (it != index_.end()) {  // replacing an existing key
        total_ -= it->second->cost;
        order_.erase(it->second);
        index_.erase(it);
    }
    while (total_ + cost > max_total_ && !order_.empty()) {  // evict from the back
        const Node& victim = order_.back();
        total_ -= victim.cost;
        index_.erase(victim.key);
        order_.pop_back();
    }
    order_.push_front(Node{key, std::move(data), cost, expires});
    index_[key] = order_.begin();
    total_ += cost;
    return true;
}

std::size_t LruCache::size_bytes() const {
    std::lock_guard<std::mutex> lock(mu_);
    return total_;
}

std::size_t LruCache::entry_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    return order_.size();
}

std::size_t LruCache::hits() const {
    std::lock_guard<std::mutex> lock(mu_);
    return hits_;
}

std::size_t LruCache::misses() const {
    std::lock_guard<std::mutex> lock(mu_);
    return misses_;
}


bool LruCache::erase(const std::string& key) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = index_.find(key);
    if (it == index_.end()) return false;
    total_ -= it->second->cost;
    order_.erase(it->second);
    index_.erase(it);
    return true;
}