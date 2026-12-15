#pragma once

#include <atomic>

namespace Util {
    // Basic spin-based, non-recursive mutex. Contention requires the owner to
    // remain runnable: use in preemptible thread context, never in an IRQ handler
    // or with interrupts/preemption disabled. Does not change interrupt state.
    class Mutex {
        static_assert(std::atomic<bool>::is_always_lock_free);

        std::atomic<bool> m_locked {false};

    public:
        constexpr Mutex() noexcept = default;
        Mutex(const Mutex&) = delete;
        Mutex& operator=(const Mutex&) = delete;
        Mutex(Mutex&&) = delete;
        Mutex& operator=(Mutex&&) = delete;

        void lock() noexcept {
            while (!try_lock()) {
                while (m_locked.load(std::memory_order_relaxed)) {
                    asm volatile("pause");
                }
            }
        }

        [[nodiscard]] bool try_lock() noexcept {
            bool expected = false;
            return m_locked.compare_exchange_strong(expected, true,
                std::memory_order_acquire, std::memory_order_relaxed);
        }

        void unlock() noexcept {
            m_locked.store(false, std::memory_order_release);
        }

        // Match the existing kernel spinlock interface too.
        void acquire() noexcept { lock(); }
        void release() noexcept { unlock(); }
    };
}
