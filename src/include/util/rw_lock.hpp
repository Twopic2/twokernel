#pragma once

#include <atomic>
#include <cstdint>

namespace Util {
    class RWLock {
        static_assert(std::atomic<std::uint32_t>::is_always_lock_free);

        static constexpr std::uint32_t WRITER = 1u << 31;
        static constexpr std::uint32_t MAX_READERS = WRITER - 1;

        std::atomic<std::uint32_t> m_state {0};

    public:
        constexpr RWLock() noexcept = default;
        RWLock(const RWLock&) = delete;
        RWLock& operator=(const RWLock&) = delete;
        RWLock(RWLock&&) = delete;
        RWLock& operator=(RWLock&&) = delete;

        void lock() noexcept {
            auto state = m_state.load(std::memory_order_relaxed);
            for (;;) {
                if (!(state & WRITER) && m_state.compare_exchange_weak(state,
                        state | WRITER, std::memory_order_acquire,
                        std::memory_order_relaxed)) {
                    break;
                }
                asm volatile("pause");
                state = m_state.load(std::memory_order_relaxed);
            }

            while (m_state.load(std::memory_order_acquire) != WRITER) {
                asm volatile("pause");
            }
        }

        [[nodiscard]] bool try_lock() noexcept {
            std::uint32_t expected = 0;
            return m_state.compare_exchange_strong(expected, WRITER,
                std::memory_order_acquire, std::memory_order_relaxed);
        }

        void unlock() noexcept {
            m_state.store(0, std::memory_order_release);
        }

        void lock_shared() noexcept {
            while (!try_lock_shared()) {
                asm volatile("pause");
            }
        }

        [[nodiscard]] bool try_lock_shared() noexcept {
            auto state = m_state.load(std::memory_order_relaxed);
            // Refuse saturation rather than overflowing into the writer bit.
            while (state < MAX_READERS) {
                if (m_state.compare_exchange_weak(state, state + 1,
                        std::memory_order_acquire, std::memory_order_relaxed)) {
                    return true;
                }
            }
            return false;
        }

        void unlock_shared() noexcept {
            m_state.fetch_sub(1, std::memory_order_release);
        }

        // acquire()/release() select exclusive (writer) ownership.
        void acquire() noexcept { lock(); }
        void release() noexcept { unlock(); }
    };
}
