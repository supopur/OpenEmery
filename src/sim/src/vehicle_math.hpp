// Vector and box helpers for vehicle bodies, their damage and scenes on vehicles. Internal to src/sim.
#pragma once

#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

// `v` of an object turned by `r`, in world axes.
inline Vec3 to_world(const Mat3& r, Vec3 v) {
    return {r.m[0][0] * v.x + r.m[0][1] * v.y + r.m[0][2] * v.z,
            r.m[1][0] * v.x + r.m[1][1] * v.y + r.m[1][2] * v.z,
            r.m[2][0] * v.x + r.m[2][1] * v.y + r.m[2][2] * v.z};
}

// `v` of the world in the space of something turned by `r`.
inline Vec3 to_local(const Mat3& r, Vec3 v) {
    return {r.m[0][0] * v.x + r.m[1][0] * v.y + r.m[2][0] * v.z, r.m[0][1] * v.x + r.m[1][1] * v.y + r.m[2][1] * v.z,
            r.m[0][2] * v.x + r.m[1][2] * v.y + r.m[2][2] * v.z};
}

inline float magnitude(Vec3 v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

inline bool finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// The rectangle a vehicle covers with its middle at `at`.
inline Obstacle footprint(const World& world, const Mover& m, Vec3 at, float height) {
    const float radius = world.radius_xy(m.slot);
    const float half_length = m.params.length > 0 ? m.params.length * 0.5f : radius;
    const float half_width = m.params.width > 0 ? m.params.width * 0.5f : radius;
    return {at.x, at.y, half_length, half_width, m.heading, at.z, at.z + height, m.id};
}

// Moves a blow onto the side of the box (`half`) it came through. `direction`: unit, level, into
// the vehicle; `point` and `direction` are in the vehicle's space.
inline Vec3 snap_to_side(Vec3 point, Vec3 direction, Vec3 half) {
    if (std::abs(direction.x) > std::abs(direction.y)) {
        point.x = std::copysign(half.x, -direction.x);
        point.y = std::clamp(point.y, -half.y, half.y);
    } else {
        point.y = std::copysign(half.y, -direction.y);
        point.x = std::clamp(point.x, -half.x, half.x);
    }
    point.z = std::clamp(point.z, half.z * 0.6f, half.z * 1.1f); // sills to windows
    return point;
}

} // namespace oe::sim
