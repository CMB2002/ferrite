#include <cstdint>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <vector>

#include "ferrite/object_pool.hpp"
#include "ferrite/spsc_queue.hpp"
#include "ferrite/types.hpp"
#include "test_framework.hpp"

using namespace ferrite;

// ------------------------------------------------------------ strong types

static_assert(!std::is_convertible_v<Price, Quantity>, "strong types must not interconvert");
static_assert(!std::is_convertible_v<std::int64_t, Price>, "construction must be explicit");
static_assert(sizeof(Price) == sizeof(std::int64_t), "strong types are zero-overhead");
static_assert(std::is_trivially_copyable_v<OrderId>);

TEST(strong_type_arithmetic_and_ordering) {
    constexpr Quantity a{10};
    constexpr Quantity b{3};
    static_assert((a - b).value() == 7);
    static_assert((a + b).value() == 13);
    CHECK(Price{5} < Price{6});
    CHECK(OrderId{1} == OrderId{1});
}

// ------------------------------------------------------------ object pool

TEST(object_pool_acquire_release_reuses_slots) {
    struct Pod {
        int x;
        int y;
    };
    ObjectPool<Pod> pool(2);
    CHECK(pool.capacity() == 2);

    Pod* a = pool.acquire(Pod{1, 2});
    Pod* b = pool.acquire(Pod{3, 4});
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    CHECK(a != b);
    CHECK(a->x == 1 && b->y == 4);
    CHECK(pool.full());
    CHECK(pool.acquire(Pod{5, 6}) == nullptr);

    pool.release(a);
    CHECK(pool.available() == 1);
    Pod* c = pool.acquire(Pod{7, 8});
    CHECK(c == a);  // LIFO free list -> hot cache line reuse
    CHECK(pool.in_use() == 2);
}

TEST(object_pool_rejects_zero_capacity) {
    CHECK_THROWS_AS(ObjectPool<int>(0), std::invalid_argument);
}

// ------------------------------------------------------------ spsc queue

TEST(spsc_queue_rejects_non_power_of_two) {
    CHECK_THROWS_AS(SpscQueue<int>(3), std::invalid_argument);
    CHECK_THROWS_AS(SpscQueue<int>(1), std::invalid_argument);
}

TEST(spsc_queue_fifo_and_full_empty) {
    SpscQueue<int> q(4);
    CHECK(!q.try_pop().has_value());
    for (int i = 0; i < 4; ++i) {
        CHECK(q.try_push(i));
    }
    CHECK(!q.try_push(99));
    CHECK(q.size_approx() == 4);
    for (int i = 0; i < 4; ++i) {
        const auto v = q.try_pop();
        REQUIRE(v.has_value());
        CHECK(*v == i);
    }
    CHECK(q.empty_approx());
}

TEST(spsc_queue_wraps_around_many_times) {
    SpscQueue<std::uint64_t> q(8);
    std::uint64_t next_out = 0;
    for (std::uint64_t i = 0; i < 1000; ++i) {
        REQUIRE(q.try_push(i));
        if (i % 3 == 0) {
            const auto v = q.try_pop();
            REQUIRE(v.has_value());
            CHECK(*v == next_out++);
        }
        while (q.size_approx() > 6) {
            CHECK(*q.try_pop() == next_out++);
        }
    }
}

TEST(spsc_queue_concurrent_producer_consumer_preserves_order) {
    constexpr std::uint64_t kCount = 2'000'000;
    SpscQueue<std::uint64_t> q(1024);

    std::jthread producer([&] {
        for (std::uint64_t i = 0; i < kCount;) {
            if (q.try_push(i)) {
                ++i;
            }
        }
    });

    std::uint64_t expected = 0;
    bool in_order = true;
    while (expected < kCount) {
        if (const auto v = q.try_pop()) {
            in_order = in_order && (*v == expected);
            ++expected;
        }
    }
    CHECK(in_order);
    CHECK(expected == kCount);
}
