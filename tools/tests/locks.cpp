// Host concurrency checks for the actual freestanding lock headers.
#include <util/mutex.hpp>
#include <util/rw_lock.hpp>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>

template<typename Predicate>
static void wait_for(Predicate ready) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            std::fputs("lock test timed out\n", stderr);
            std::abort();
        }
        std::this_thread::yield();
    }
}

static void mutex_contention() {
    Util::Mutex mutex;
    unsigned value = 0;
    std::vector<std::thread> workers;
    for (int i = 0; i < 4; ++i) {
        workers.emplace_back([&] {
            for (int n = 0; n < 25000; ++n) {
                std::lock_guard guard(mutex);
                ++value;
            }
        });
    }
    for (auto& worker : workers) worker.join();
    assert(value == 100000);
}

static void simultaneous_readers() {
    Util::RWLock lock;
    std::atomic<unsigned> admitted {0};
    std::atomic<bool> leave {false};
    std::vector<std::thread> readers;
    lock.lock_shared();
    for (int i = 0; i < 4; ++i) {
        readers.emplace_back([&] {
            std::shared_lock guard(lock);
            admitted.fetch_add(1);
            wait_for([&] { return leave.load(); });
        });
    }
    wait_for([&] { return admitted.load() == 4; });
    assert(!lock.try_lock());
    leave.store(true);
    for (auto& reader : readers) reader.join();
    assert(!lock.try_lock()); // The original reader still holds ownership.
    lock.unlock_shared();
    assert(lock.try_lock());
    lock.unlock();
}

static void writer_reservation() {
    Util::RWLock lock;
    std::atomic<bool> writing {false};
    std::atomic<bool> leave {false};
    lock.lock_shared();
    std::thread writer([&] {
        std::unique_lock guard(lock);
        writing.store(true);
        wait_for([&] { return leave.load(); });
    });

    // With the original reader held, a failed shared acquisition demonstrates
    // that the waiting writer reserved admission before entering the lock.
    wait_for([&] {
        if (!lock.try_lock_shared()) return true;
        lock.unlock_shared();
        return false;
    });
    assert(!writing.load());
    assert(!lock.try_lock());
    lock.unlock_shared();
    wait_for([&] { return writing.load(); });
    assert(!lock.try_lock_shared());
    assert(!lock.try_lock());
    leave.store(true);
    writer.join();
    assert(lock.try_lock_shared());
    lock.unlock_shared();
}

static void mixed_contention() {
    Util::RWLock lock;
    unsigned value = 0;
    unsigned mirror = ~value;
    std::atomic<bool> start {false};
    std::vector<std::thread> workers;
    for (int i = 0; i < 2; ++i) {
        workers.emplace_back([&] {
            wait_for([&] { return start.load(); });
            for (int n = 0; n < 20000; ++n) {
                std::unique_lock guard(lock);
                assert(mirror == ~value);
                ++value;
                mirror = ~value;
            }
        });
    }
    for (int i = 0; i < 4; ++i) {
        workers.emplace_back([&] {
            wait_for([&] { return start.load(); });
            for (int n = 0; n < 20000; ++n) {
                std::shared_lock guard(lock);
                assert(mirror == ~value);
            }
        });
    }
    start.store(true);
    for (auto& worker : workers) worker.join();
    assert(value == 40000);
    assert(mirror == ~value);
}

int main() {
    mutex_contention();
    simultaneous_readers();
    writer_reservation();
    mixed_contention();
    std::puts("All lock concurrency tests passed");
}
