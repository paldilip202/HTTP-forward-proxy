#include <iostream>
#include <string>
#include <thread>
#include <vector>
#include <chrono>

#include "lru_cache.hpp"

static int failures = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::cerr << "FAIL line " << __LINE__ << ": " #cond << "\n"; \
            ++failures;                                                  \
        }                                                                \
    } while (0)

int main() {
    {   // basic hit and miss
        LruCache c(1000, 500);
        CHECK(c.get("a") == nullptr);
        CHECK(c.put("a", "hello"));
        auto v = c.get("a");
        CHECK(v != nullptr && *v == "hello");
        CHECK(c.hits() == 1 && c.misses() == 1);
    }
    {   // the least recently used entry is evicted first
        LruCache c(25, 25);  // each entry below costs 11 bytes, so two fit
        c.put("a", std::string(10, 'x'));
        c.put("b", std::string(10, 'y'));
        c.get("a");                        // a is now the most recently used
        c.put("c", std::string(10, 'z'));  // no room: evicts b
        CHECK(c.get("b") == nullptr);
        CHECK(c.get("a") != nullptr);
        CHECK(c.get("c") != nullptr);
        CHECK(c.entry_count() == 2);
    }
    {   // too big to cache
        LruCache c(100, 20);
        CHECK(!c.put("big", std::string(30, 'x')));
        CHECK(c.entry_count() == 0 && c.size_bytes() == 0);
    }
    {   // replacing a key does not double count
        LruCache c(100, 100);
        c.put("a", std::string(10, 'x'));
        c.put("a", std::string(20, 'y'));
        CHECK(c.entry_count() == 1);
        CHECK(c.size_bytes() == 1 + 20);
        CHECK(*c.get("a") == std::string(20, 'y'));
    }
    {   // a reader keeps its data even after the entry is evicted
        LruCache c(25, 25);
        c.put("a", std::string(10, 'x'));
        c.put("b", std::string(10, 'y'));
        auto held = c.get("a");
        c.put("c", std::string(10, 'z'));  // evicts b
        c.put("d", std::string(10, 'w'));  // evicts a
        CHECK(c.get("a") == nullptr);
        CHECK(held != nullptr && *held == std::string(10, 'x'));
    }
    {   // several threads at once
        LruCache c(2000, 500);
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&c, t] {
                for (int i = 0; i < 20000; ++i) {
                    std::string key = "k" + std::to_string((i * 7 + t) % 50);
                    if (i % 3 == 0) c.put(key, std::string(100, 'x'));
                    else c.get(key);
                }
            });
        }
        for (auto& th : threads) th.join();
        CHECK(c.size_bytes() <= 2000);
    }
    {   // entries expire (a fake clock lets the test control time)
        LruCache::Clock::time_point fake{};
        LruCache c(1000, 500, [&] { return fake; });
        c.put("a", "x", std::chrono::seconds(10));
        CHECK(c.get("a") != nullptr);
        fake += std::chrono::seconds(9);
        CHECK(c.get("a") != nullptr);       // 9 s: still fresh
        fake += std::chrono::seconds(1);
        CHECK(c.get("a") == nullptr);       // 10 s: expired
        CHECK(c.entry_count() == 0 && c.size_bytes() == 0);  // and its bytes are released
    }
    {   // erase removes an entry and releases its bytes
        LruCache c(1000, 500);
        c.put("a", "hello");
        CHECK(c.erase("a"));
        CHECK(!c.erase("a"));
        CHECK(c.get("a") == nullptr);
        CHECK(c.entry_count() == 0 && c.size_bytes() == 0);
    }
    if (failures == 0) std::cout << "all checks passed\n";
    return failures == 0 ? 0 : 1;
}