#include <fcntl.h>
#include <unistd.h>

#include <atomic>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

#include "thread_pool.hpp"

static int failures = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::cerr << "FAIL line " << __LINE__ << ": " #cond << "\n"; \
            ++failures;                                                  \
        }                                                                \
    } while (0)

static Socket make_fd() { return Socket(::open("/dev/null", O_RDONLY)); }  // a real, harmless fd

int main() {
    {   // every submitted connection is handled exactly once
        std::atomic<int> handled{0};
        {
            ThreadPool pool(4, 1000, [&](Socket) { ++handled; });
            for (int i = 0; i < 100; ++i) {
                Socket s = make_fd();
                CHECK(pool.try_submit(s));
            }
        }  // the destructor finishes queued work and joins the workers
        CHECK(handled.load() == 100);
    }
    {   // a full queue rejects new connections and leaves the socket with the caller
        std::promise<void> gate;
        auto gate_future = gate.get_future().share();
        std::atomic<int> started{0}, done{0};
        {
            ThreadPool pool(1, 1, [&](Socket) {
                ++started;
                gate_future.wait();  // hold the only worker busy
                ++done;
            });
            Socket a = make_fd(), b = make_fd(), c = make_fd();
            CHECK(pool.try_submit(a));
            while (started.load() < 1) std::this_thread::yield();  // worker has taken a
            CHECK(pool.try_submit(b));   // fills the queue
            CHECK(!b.valid());           // accepted: ownership moved into the pool
            CHECK(!pool.try_submit(c));  // queue full: rejected
            CHECK(c.valid());            // rejected: we still own it
            gate.set_value();
        }
        CHECK(done.load() == 2);
    }
    {   // a throwing handler does not kill the pool
        std::atomic<int> handled{0};
        {
            ThreadPool pool(2, 100, [&](Socket) {
                ++handled;
                throw std::runtime_error("boom");
            });
            for (int i = 0; i < 10; ++i) {
                Socket s = make_fd();
                pool.try_submit(s);
            }
        }
        CHECK(handled.load() == 10);
    }

    if (failures == 0) std::cout << "all checks passed\n";
    return failures == 0 ? 0 : 1;
}