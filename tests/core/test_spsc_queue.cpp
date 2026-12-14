#include "oe/core/spsc_queue.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <thread>

TEST_CASE("SpscQueue keeps order and refuses when full") {
    oe::SpscQueue<int> q(3); // rounded up to 4
    CHECK(q.capacity() == 4);
    int v = 0;
    CHECK_FALSE(q.pop(v));
    for (int i = 0; i < 4; ++i) {
        CHECK(q.push(i));
    }
    CHECK_FALSE(q.push(99));
    CHECK(q.size() == 4);
    for (int i = 0; i < 4; ++i) {
        REQUIRE(q.pop(v));
        CHECK(v == i);
    }
    CHECK_FALSE(q.pop(v));
    // Wrapping around many times.
    for (int i = 0; i < 1000; ++i) {
        CHECK(q.push(i));
        CHECK(q.pop(v));
        CHECK(v == i);
    }
}

TEST_CASE("SpscQueue across two threads") {
    oe::SpscQueue<std::uint64_t> q(64);
    constexpr std::uint64_t kCount = 200000;
    std::thread producer([&] {
        for (std::uint64_t i = 0; i < kCount;) {
            if (q.push(i)) {
                ++i;
            }
        }
    });
    std::uint64_t expected = 0;
    bool in_order = true;
    while (expected < kCount) {
        std::uint64_t v = 0;
        if (q.pop(v)) {
            in_order = in_order && v == expected;
            ++expected;
        }
    }
    producer.join();
    CHECK(in_order);
}
