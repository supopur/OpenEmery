#include "oe/render/removed_part.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::render {

namespace {

// Choices to tune.
constexpr float kDropEnds = 0.45f; // of the time: the lower edge is on the ground
constexpr float kFallEnds = 0.88f; // then it has turned flat; the rest is one small bounce
constexpr float kBounce = 0.07f;   // radians

float lowest_corner(const Mat4& m, const Aabb& box) {
    float lowest = 0;
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner{(i & 1) ? box.max.x : box.min.x, (i & 2) ? box.max.y : box.min.y,
                          (i & 4) ? box.max.z : box.min.z};
        const float z = transform_point(m, corner).z;
        lowest = i == 0 ? z : std::min(lowest, z);
    }
    return lowest;
}

Mat4 falling_transform(const PartMove& move, const Aabb& box, float k) {
    const Vec3 centre = (box.min + box.max) * 0.5f;
    const float side = centre.y < 0 ? -1.0f : 1.0f;
    const Vec3 edge = transform_point(move.base, {centre.x, side < 0 ? box.min.y : box.max.y, box.min.z});
    const Vec3 middle = transform_point(move.base, centre);

    // The turn that brings the outer face down.
    const Vec3 facing = normalize(transform_direction(move.base, {0, side, 0}));
    const Vec3 down{0, 0, -1};
    const Vec3 turn = cross(facing, down);
    Vec3 axis = normalize(transform_direction(move.base, {-side, 0, 0}));
    float full = 0;
    if (length(turn) > 1e-4f) {
        axis = normalize(turn);
        full = std::acos(std::clamp(dot(facing, down), -1.0f, 1.0f));
    } else if (facing.z > 0) {
        full = std::numbers::pi_v<float>;
    }

    const auto at = [&](float t, float angle) {
        const float heading = std::lerp(move.from_heading, move.to_heading, t);
        const Vec3 offset = move.from_offset * (1 - t) + move.to_offset * t;
        const Mat4 tipped = translation(edge) * matrix_from(axis_angle(axis, angle), {}) *
                            translation(edge * -1) * move.base;
        return translation(middle + offset) * matrix_from(axis_angle({0, 0, 1}, heading), {}) *
               translation(middle * -1) * tipped;
    };
    float angle = full;
    if (k < kFallEnds) {
        const float u = k / kFallEnds;
        angle = full * u * u;
    } else if (k < 1) {
        angle = full - kBounce * std::sin(std::numbers::pi_v<float> * (k - kFallEnds) / (1 - kFallEnds));
    }
    Mat4 out = at(k, angle);
    const float d = std::min(k / kDropEnds, 1.0f);
    const float drop = (move.ground - lowest_corner(at(1, full), box)) * d * d;
    out.m[2][3] += drop;
    // Never into the ground on the way; a part that starts below it is not thrown up.
    const float floor = std::min(move.ground, lowest_corner(at(0, 0), box));
    out.m[2][3] += std::max(0.0f, floor - lowest_corner(out, box));
    return out;
}

} // namespace

float part_move_progress(double start, float seconds, double time) {
    if (!(seconds > 0)) {
        return 1;
    }
    return static_cast<float>(std::clamp((time - start) / static_cast<double>(seconds), 0.0, 1.0));
}

Mat4 removed_part_transform(const PartMove& move, const Aabb& box, double time) {
    const float k = part_move_progress(move.start, move.seconds, time);
    if (move.fall) {
        return falling_transform(move, box, k);
    }
    const Vec3 centre = (box.min + box.max) * 0.5f;
    const Vec3 size = box.max - box.min;
    const Vec3 middle = transform_point(move.base, centre);

    // The turn that lays the part flat: `angle` about the horizontal `axis`.
    Vec3 axis{1, 0, 0};
    float angle = 0;
    if (move.lay) {
        Vec3 out{};
        if (size.x < size.y && size.x < size.z) {
            out.x = centre.x < 0 ? -1.0f : 1.0f;
        } else if (size.y < size.z) {
            out.y = centre.y < 0 ? -1.0f : 1.0f;
        } else {
            out.z = centre.z < 0 ? -1.0f : 1.0f;
        }
        const Vec3 facing = normalize(transform_direction(move.base, out));
        const Vec3 turn = cross(facing, {0, 0, 1});
        if (length(turn) > 1e-4f) {
            axis = normalize(turn);
            angle = std::acos(std::clamp(facing.z, -1.0f, 1.0f));
        } else if (facing.z < 0) {
            angle = std::numbers::pi_v<float>;
        }
    }

    const auto at = [&](float t) {
        const float heading = std::lerp(move.from_heading, move.to_heading, t);
        const Quat q = axis_angle({0, 0, 1}, heading) * axis_angle(axis, angle * t);
        const Vec3 offset = move.from_offset * (1 - t) + move.to_offset * t;
        return translation(middle + offset) * matrix_from(q, {}) * translation(middle * -1) * move.base;
    };
    Mat4 out = at(k);
    if (move.lay) {
        const Mat4 end = at(1);
        out.m[2][3] += (move.ground - lowest_corner(end, box)) * k;
    }
    return out;
}

} // namespace oe::render
