// A wheel torn off in a crash (oe/render/loose_wheel.hpp): it rolls, falls over and stays down.
#include "oe/render/loose_wheel.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace oe;
using namespace oe::render;

namespace {

float flat_ground(float, float) {
    return 100;
}

// The lowest point of the tyre above the ground.
float lowest(const LooseWheel& w, const LooseWheelStart& s) {
    float low = 1e9f;
    for (int i = 0; i < 64; ++i) {
        const float a = static_cast<float>(i) * 0.0981748f;
        for (const float side : {-s.half_width, s.half_width}) {
            low = std::min(low, transform_point(w.pose(), {s.radius * std::sin(a), side, s.radius * std::cos(a)}).z);
        }
    }
    return low - 100;
}

} // namespace

TEST_CASE("loose wheel: rolls away, tips over and lies flat on the ground") {
    for (std::uint32_t seed = 0; seed < 8; ++seed) {
        LooseWheelStart start;
        start.hub = {500, 200, 114};
        start.heading = 0.4f;
        start.speed = 420;
        start.seed = seed * 37 + (seed & 1);
        LooseWheel w(start, flat_ground);
        w.advance(0.5f);
        const Vec3 soon = transform_point(w.pose(), {});
        CHECK_FALSE(w.resting());
        CHECK(length(soon - start.hub) > 100); // it is on its way
        CHECK(std::abs(transform_direction(w.pose(), {0, 1, 0}).z) < 0.5f); // upright
        float time = 0.5f;
        while (!w.resting() && time < 20) {
            w.advance(1.0f / 60);
            time += 1.0f / 60;
            const float low = lowest(w, start);
            CHECK(low > -0.6f);
            CHECK(low < 60);
        }
        CHECK(w.resting());
        CHECK(time < 10);
        CHECK(std::abs(transform_direction(w.pose(), {0, 1, 0}).z) > 0.99f); // flat
        const Vec3 at = transform_point(w.pose(), {});
        CHECK(at.z == doctest::Approx(105).epsilon(0.01));
        CHECK(length(at - start.hub) < 1000);
        w.advance(5);
        CHECK(transform_point(w.pose(), {}) == at);
    }
}

TEST_CASE("loose wheel: one long step ends as many short ones do") {
    LooseWheelStart start;
    start.hub = {0, 0, 114};
    LooseWheel once(start, flat_ground), often(start, flat_ground);
    once.advance(20);
    for (int i = 0; i < 1200; ++i) {
        often.advance(1.0f / 60);
    }
    CHECK(once.resting());
    CHECK(often.resting());
    CHECK(length(transform_point(once.pose(), {}) - transform_point(often.pose(), {})) < 30);
}
