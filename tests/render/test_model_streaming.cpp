#include "oe/render/model_streaming.hpp"
#include "oe/render/range_allocator.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <random>
#include <vector>

using namespace oe;
using namespace oe::render;
using Id = ModelStreaming::Id;

namespace {

// `count` groups in a row along X, 100 apart, each drawn at one place and `bytes` large.
struct Row {
    ModelStreaming streaming;
    std::uint64_t bytes = 10, resident = 0;
    std::vector<Id> load, drop;

    explicit Row(std::size_t count, std::uint64_t budget) {
        streaming.budget = budget;
        for (std::size_t i = 0; i < count; ++i) {
            streaming.add_place(streaming.add(), {static_cast<float>(i) * 100, 0, 0}, 10);
        }
    }
    // One frame, after which everything asked for has arrived.
    void frame(float x, bool whole = true) {
        load.clear();
        drop.clear();
        streaming.update({x, 0, 0}, resident, whole, load, drop);
        resident -= bytes * drop.size();
        for (const Id id : load) {
            streaming.finished(id, bytes);
            resident += bytes;
        }
    }
    void settle(float x) {
        for (int i = 0; i < 100; ++i) {
            frame(x);
        }
    }
    bool in(Id id) const { return streaming.state(id) == ModelStreaming::State::In; }
};

} // namespace

TEST_CASE("model streaming: a map that fits is loaded completely, nearest first, and left alone") {
    Row row(50, std::uint64_t{1} << 30);
    row.frame(2000);
    REQUIRE(row.load.size() == 50);
    CHECK(row.load.front() == 20);
    CHECK(row.streaming.complete());
    CHECK(row.streaming.settled());
    row.frame(0);
    row.frame(4900);
    CHECK(row.load.empty());
    CHECK(row.streaming.drops() == 0);
}

TEST_CASE("model streaming: a budget keeps what is nearest and follows the camera") {
    Row row(100, 200); // room for 20
    row.settle(0);
    CHECK(row.streaming.settled());
    CHECK_FALSE(row.streaming.complete());
    CHECK(row.resident <= 200);
    CHECK(row.in(0));
    CHECK_FALSE(row.in(60));
    for (float x = 0; x <= 6000; x += 50) {
        row.frame(x);
        CHECK(row.resident <= 200);
    }
    row.settle(6000);
    CHECK(row.in(60));
    CHECK(row.in(58));
    CHECK_FALSE(row.in(0));
    CHECK(row.streaming.drops() > 0);
}

TEST_CASE("model streaming: a camera that stands still or trembles loads nothing again") {
    Row row(100, 200);
    row.settle(3000);
    const auto loads = row.streaming.loads();
    for (int i = 0; i < 200; ++i) {
        row.frame(3000);
        row.frame(3004);
    }
    CHECK(row.streaming.loads() == loads);
}

TEST_CASE("model streaming: large things stay from further away") {
    ModelStreaming s;
    const Id small = s.add(), large = s.add();
    s.add_place(small, {500, 0, 0}, 10);
    s.add_place(large, {2000, 0, 0}, 400);
    std::vector<Id> load, drop;
    s.in_flight = 1;
    s.update({0, 0, 0}, 0, true, load, drop);
    REQUIRE(load.size() == 1);
    CHECK(load[0] == large);
}

TEST_CASE("model streaming: pinned groups come first, over the budget, and are never dropped") {
    Row row(100, 200);
    for (Id id = 70; id < 100; ++id) {
        row.streaming.pin(id);
    }
    row.settle(0);
    for (Id id = 70; id < 100; ++id) {
        CHECK(row.in(id));
    }
    row.settle(9900);
    row.settle(0);
    CHECK(row.in(99));
    CHECK(row.streaming.drops() == 0); // nothing else ever fitted
    CHECK(row.streaming.settled());
}

TEST_CASE("model streaming: sizes are learned, so that late large groups do not break the budget") {
    ModelStreaming s;
    s.budget = std::uint64_t{100} << 20;
    s.in_flight = 4;
    for (int i = 0; i < 200; ++i) {
        s.add_place(s.add(), {static_cast<float>(i) * 100, 0, 0}, 10);
    }
    std::uint64_t resident = 0, most = 0;
    std::vector<Id> load, drop;
    for (int i = 0; i < 200; ++i) {
        load.clear();
        s.update({0, 0, 0}, resident, true, load, drop);
        for (const Id id : load) {
            s.finished(id, std::uint64_t{10} << 20);
            resident += std::uint64_t{10} << 20;
        }
        most = std::max(most, resident);
    }
    CHECK(drop.empty());
    CHECK(most <= s.budget);
    CHECK(s.settled());
}

TEST_CASE("model streaming: a sweep spread over frames ends at the same groups") {
    Row all(300, 500), parts(300, 500);
    parts.streaming.places_per_update = 7;
    all.settle(15000);
    for (int i = 0; i < 5000; ++i) {
        parts.frame(15000, false);
    }
    for (Id id = 0; id < 300; ++id) {
        CHECK(all.in(id) == parts.in(id));
    }
}

TEST_CASE("model streaming: it is not settled while it still looks around from a new place") {
    Row row(300, 500);
    row.streaming.places_per_update = 7;
    row.settle(0);
    REQUIRE(row.streaming.settled());
    int frames = 0;
    do {
        row.frame(20000, false);
    } while (!row.streaming.settled() && ++frames < 10000);
    CHECK(frames > 10);
    for (Id id = 190; id < 210; ++id) {
        CHECK(row.in(id));
    }
    CHECK_FALSE(row.in(0));
}

TEST_CASE("model streaming: no groups are complete at once") {
    ModelStreaming s;
    std::vector<Id> load, drop;
    s.update({}, 0, true, load, drop);
    CHECK(s.complete());
    CHECK(s.settled());
}

TEST_CASE("range allocator: ranges never overlap and all of it comes back") {
    RangeAllocator ranges(1000);
    CHECK(ranges.take(1001) == std::nullopt);
    CHECK(ranges.take(0) == 0u);
    std::mt19937 random(7);
    struct Range {
        std::uint32_t at, size;
    };
    std::vector<Range> held;
    for (int i = 0; i < 5000; ++i) {
        if (held.empty() || random() % 2 == 0) {
            const std::uint32_t size = 1 + static_cast<std::uint32_t>(random() % 90);
            if (const auto at = ranges.take(size)) {
                CHECK(*at + size <= 1000);
                for (const Range& r : held) {
                    CHECK((*at + size <= r.at || r.at + r.size <= *at));
                }
                held.push_back({*at, size});
            }
        } else {
            const std::size_t k = random() % held.size();
            ranges.give_back(held[k].at, held[k].size);
            held[k] = held.back();
            held.pop_back();
        }
    }
    for (const Range& r : held) {
        ranges.give_back(r.at, r.size);
    }
    CHECK(ranges.used() == 0);
    CHECK(ranges.gaps() == 1);
    CHECK(ranges.take(1000) == 0u);
}
