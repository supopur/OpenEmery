#include "oe/audio/spatial.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using namespace oe::audio;
using oe::Vec2;
using oe::Vec3;

TEST_CASE("distance gain: flat, then inverse distance, then fading to silence") {
    const Attenuation a{100, 10000, 1};
    CHECK(distance_gain(0, a) == 1);
    CHECK(distance_gain(100, a) == 1);
    CHECK(distance_gain(200, a) == doctest::Approx(0.5));
    CHECK(distance_gain(400, a) == doctest::Approx(0.25));
    CHECK(distance_gain(10000, a) == 0);
    CHECK(distance_gain(1e9f, a) == 0);
    // The last quarter fades out smoothly and monotonically.
    float last = distance_gain(7400, a);
    for (float d = 7500; d < 10000; d += 100) {
        const float g = distance_gain(d, a);
        CHECK(g <= last);
        last = g;
    }
    CHECK(distance_gain(9990, a) < 0.001f);
    const Attenuation half{100, 10000, 0.5f};
    CHECK(distance_gain(300, half) == doctest::Approx(0.5));
    CHECK(distance_gain(NAN, a) == 1);
}

TEST_CASE("equal-power panning") {
    const auto c = pan_gains(0);
    CHECK(c.left == doctest::Approx(std::sqrt(0.5)));
    CHECK(c.right == doctest::Approx(std::sqrt(0.5)));
    CHECK(pan_gains(-1).left == doctest::Approx(1));
    CHECK(pan_gains(-1).right == doctest::Approx(0).epsilon(1e-6));
    CHECK(pan_gains(1).right == doctest::Approx(1));
    for (float p = -1; p <= 1; p += 0.125f) {
        const auto g = pan_gains(p);
        CHECK(g.left * g.left + g.right * g.right == doctest::Approx(1));
    }
    CHECK(pan_gains(NAN).left == doctest::Approx(std::sqrt(0.5)));
}

TEST_CASE("pan follows the listener's orientation") {
    Listener l; // looking along +Y, Z up: +X is to the right
    CHECK(pan_of(l, {100, 0, 0}) == doctest::Approx(1));
    CHECK(pan_of(l, {-100, 0, 0}) == doctest::Approx(-1));
    CHECK(pan_of(l, {0, 100, 0}) == doctest::Approx(0));
    CHECK(pan_of(l, {0, 0, 100}) == doctest::Approx(0));
    CHECK(pan_of(l, {100, 100, 0}) == doctest::Approx(std::sqrt(0.5)));
    l.forward = {1, 0, 0}; // turned right: +X ahead, -Y to the right
    CHECK(pan_of(l, {0, -50, 0}) == doctest::Approx(1));
    CHECK(pan_of(l, l.position) == 0);
}

TEST_CASE("Doppler factor") {
    Listener l;
    const float c = 340;
    // A source approaching at a tenth of the speed of sound: c / (c - v).
    CHECK(doppler_factor({0, 100, 0}, {0, -34, 0}, l, c) == doctest::Approx(340.0 / 306.0));
    // Receding: c / (c + v).
    CHECK(doppler_factor({0, 100, 0}, {0, 34, 0}, l, c) == doctest::Approx(340.0 / 374.0));
    // Passing sideways: no shift.
    CHECK(doppler_factor({0, 100, 0}, {50, 0, 0}, l, c) == doctest::Approx(1));
    // The listener moving towards a still source: (c + v) / c.
    l.velocity = {0, 34, 0};
    CHECK(doppler_factor({0, 100, 0}, {}, l, c) == doctest::Approx(374.0 / 340.0));
    // Faster than sound is capped, never infinite or negative.
    l.velocity = {};
    const float f = doppler_factor({0, 100, 0}, {0, -1e6f, 0}, l, c);
    CHECK(f == doctest::Approx(2));
    CHECK(doppler_factor({0, 100, 0}, {0, -34, 0}, l, c, 0) == 1);
}

TEST_CASE("nearest point of a polygon") {
    const std::vector<Vec2> square{{0, 0}, {100, 0}, {100, 100}, {0, 100}};
    bool inside = false;
    Vec2 q = nearest_point_in_polygon(square, {50, 50}, &inside);
    CHECK(inside);
    CHECK(q == Vec2{50, 50});
    q = nearest_point_in_polygon(square, {150, 50}, &inside);
    CHECK_FALSE(inside);
    CHECK(q.x == doctest::Approx(100));
    CHECK(q.y == doctest::Approx(50));
    q = nearest_point_in_polygon(square, {-10, -10}, &inside);
    CHECK(q == Vec2{0, 0});
    // A concave polygon (L shape): the notch is outside.
    const std::vector<Vec2> l_shape{{0, 0}, {100, 0}, {100, 50}, {50, 50}, {50, 100}, {0, 100}};
    nearest_point_in_polygon(l_shape, {75, 75}, &inside);
    CHECK_FALSE(inside);
    nearest_point_in_polygon(l_shape, {25, 75}, &inside);
    CHECK(inside);
    // Degenerate input.
    nearest_point_in_polygon({}, {1, 2}, &inside);
    CHECK_FALSE(inside);
}
