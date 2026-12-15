#include <tests/ktest.hpp>
#include <util/mutex.hpp>
#include <util/rw_lock.hpp>
#include <type_traits>

namespace Tests {
    namespace {
        constinit Util::Mutex g_mutex;
        constinit Util::RWLock g_rw_lock;

        static_assert(!std::is_copy_constructible_v<Util::Mutex>);
        static_assert(!std::is_move_constructible_v<Util::Mutex>);
        static_assert(!std::is_copy_assignable_v<Util::Mutex>);
        static_assert(!std::is_move_assignable_v<Util::Mutex>);
        static_assert(!std::is_copy_constructible_v<Util::RWLock>);
        static_assert(!std::is_move_constructible_v<Util::RWLock>);
        static_assert(!std::is_copy_assignable_v<Util::RWLock>);
        static_assert(!std::is_move_assignable_v<Util::RWLock>);
    }

    TEST_CASE("a mutex excludes another acquisition until unlocked", "[sync][mutex]") {
        Util::Mutex mutex;
        mutex.lock();
        CHECK_FALSE(mutex.try_lock());
        mutex.unlock();

        REQUIRE(mutex.try_lock());
        mutex.unlock();
        mutex.acquire();
        CHECK_FALSE(mutex.try_lock());
        mutex.release();
    }

    TEST_CASE("kernel-lifetime locks are constant-initialised and reusable", "[sync]") {
        REQUIRE(g_mutex.try_lock());
        g_mutex.unlock();
        REQUIRE(g_rw_lock.try_lock_shared());
        g_rw_lock.unlock_shared();
        REQUIRE(g_rw_lock.try_lock());
        g_rw_lock.unlock();
    }

    TEST_CASE("readers coexist and all must leave before a writer enters", "[sync][rwlock]") {
        Util::RWLock lock;
        lock.lock_shared();
        REQUIRE(lock.try_lock_shared());
        CHECK_FALSE(lock.try_lock());

        lock.unlock_shared();
        CHECK_FALSE(lock.try_lock());
        lock.unlock_shared();

        REQUIRE(lock.try_lock());
        lock.unlock();
    }

    TEST_CASE("a writer excludes both readers and other writers", "[sync][rwlock]") {
        Util::RWLock lock;
        lock.lock();
        CHECK_FALSE(lock.try_lock());
        CHECK_FALSE(lock.try_lock_shared());
        lock.unlock();

        REQUIRE(lock.try_lock_shared());
        lock.unlock_shared();
        lock.acquire();
        CHECK_FALSE(lock.try_lock_shared());
        lock.release();
    }

    TEST_CASE("read and write ownership can alternate repeatedly", "[sync][rwlock]") {
        Util::RWLock lock;
        for (int i = 0; i < 100; ++i) {
            lock.lock_shared();
            CHECK_FALSE(lock.try_lock());
            lock.unlock_shared();
            REQUIRE(lock.try_lock());
            CHECK_FALSE(lock.try_lock_shared());
            lock.unlock();
        }
    }
}
