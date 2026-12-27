// Parts taken off a vehicle (oe/render/removed_part.hpp): on the car at the start, flat on the
// ground at the end.
#include "oe/render/math.hpp"
#include "oe/render/removed_part.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace oe;
using namespace oe::render;

namespace {

// A door: 60 long, 4 thick, 60 high, on the given side of the car (+1 left, -1 right).
Aabb door(float side) {
    const float a = side * 38, b = side * 42;
    return {{-20, std::min(a, b), 30}, {40, std::max(a, b), 90}};
}

// The car turned by a quarter, somewhere in the world.
Mat4 car() {
    Mat3 turn;
    turn.m = {{{0, -1, 0}, {1, 0, 0}, {0, 0, 1}}};
    return affine(turn, {1000, 2000, 10});
}

struct Extent {
    float low, high;
};
Extent heights(const Mat4& m, const Aabb& b) {
    Extent e{1e9f, -1e9f};
    for (int i = 0; i < 8; ++i) {
        const Vec3 p{(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z};
        const float z = transform_point(m, p).z;
        e = {std::min(e.low, z), std::max(e.high, z)};
    }
    return e;
}

bool same(const Mat4& a, const Mat4& b) {
    for (std::size_t r = 0; r < 4; ++r) {
        for (std::size_t c = 0; c < 4; ++c) {
            if (std::abs(a.m[r][c] - b.m[r][c]) > 0.01f) return false;
        }
    }
    return true;
}

PartMove cut_and_lay(float side) {
    PartMove move;
    move.base = car();
    move.to_offset = {side * -80, 0, 0};
    move.to_heading = 0.5f;
    move.ground = 10;
    move.start = 5;
    move.seconds = 2;
    move.lay = true;
    return move;
}

} // namespace

TEST_CASE("removed part: starts where it is on the car") {
    for (const float side : {1.0f, -1.0f}) {
        const PartMove move = cut_and_lay(side);
        CHECK(same(removed_part_transform(move, door(side), 5), move.base));
        CHECK(same(removed_part_transform(move, door(side), 0), move.base));
    }
}

TEST_CASE("removed part: left and right doors end flat on the ground, outer face up") {
    for (const float side : {1.0f, -1.0f}) {
        const PartMove move = cut_and_lay(side);
        const Mat4 end = removed_part_transform(move, door(side), 7);
        const Extent e = heights(end, door(side));
        CHECK(e.low == doctest::Approx(10).epsilon(0.01));
        CHECK(e.high - e.low == doctest::Approx(4).epsilon(0.01));
        CHECK(transform_direction(end, {0, side, 0}).z == doctest::Approx(1));
        CHECK(same(removed_part_transform(move, door(side), 100), end));
    }
}

TEST_CASE("removed part: a falling door tips outward and lands flat on its outer face") {
    for (const float side : {1.0f, -1.0f}) {
        PartMove move;
        move.base = car();
        move.ground = 10;
        move.start = 5;
        move.seconds = 2;
        move.fall = true;
        CHECK(same(removed_part_transform(move, door(side), 5), move.base));
        const Mat4 soon = removed_part_transform(move, door(side), 5.01);
        CHECK(std::abs(heights(soon, door(side)).low - heights(move.base, door(side)).low) < 0.1f);
        for (int i = 0; i <= 40; ++i) {
            const Mat4 m = removed_part_transform(move, door(side), 5 + i * 0.05);
            CHECK(heights(m, door(side)).low >= 9.99f);
        }
        const Mat4 end = removed_part_transform(move, door(side), 7);
        const Extent e = heights(end, door(side));
        CHECK(e.low == doctest::Approx(10).epsilon(0.01));
        CHECK(e.high - e.low == doctest::Approx(4).epsilon(0.01));
        CHECK(transform_direction(end, {0, side, 0}).z == doctest::Approx(-1));
        // It went out, away from the car.
        const Vec3 centre = (door(side).min + door(side).max) * 0.5f;
        const Vec3 moved = transform_point(end, centre) - transform_point(move.base, centre);
        const Vec3 outward = transform_direction(move.base, {0, side, 0});
        CHECK(moved.x * outward.x + moved.y * outward.y > 20);
    }
}

TEST_CASE("removed part: a door of a tilted car still ends flat") {
    PartMove move;
    const float c = std::cos(0.2f), s = std::sin(0.2f);
    Mat3 roll;
    roll.m = {{{1, 0, 0}, {0, c, -s}, {0, s, c}}};
    move.base = affine(roll, {0, 0, 5});
    move.fall = true;
    const Mat4 end = removed_part_transform(move, door(1), 0);
    const Extent e = heights(end, door(1));
    CHECK(e.low == doctest::Approx(0).epsilon(0.01));
    CHECK(e.high == doctest::Approx(4).epsilon(0.01));
}

TEST_CASE("removed part: without lay or time it is moved by the offset only") {
    PartMove move;
    move.to_offset = {0, 0, 25};
    const Mat4 m = removed_part_transform(move, door(1), 0);
    CHECK(same(m, translation({0, 0, 25})));
    CHECK(part_move_progress(3, 0, 0) == 1);
    CHECK(part_move_progress(3, 2, 4) == doctest::Approx(0.5f));
}

TEST_CASE("removed part: an empty box gives numbers") {
    PartMove move = cut_and_lay(1);
    const Mat4 m = removed_part_transform(move, {}, 6);
    for (const auto& row : m.m) {
        for (const float v : row) CHECK(std::isfinite(v));
    }
}
