#pragma once
// Vector helpers for the simulation, on the value types of oe/core/math.hpp.
// Distances on the ground ignore Z (the `_xy` functions); headings are angles
// around +Z in radians, 0 along +X, counter-clockwise.

#include "oe/core/math.hpp"

#include <cmath>
#include <numbers>

namespace oe::sim {

inline Vec3 operator+(Vec3 a, Vec3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Vec3 operator-(Vec3 a, Vec3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Vec3 operator*(Vec3 a, float s) {
    return {a.x * s, a.y * s, a.z * s};
}
inline Vec3 lerp(Vec3 a, Vec3 b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}
inline float length_xy(Vec3 a) {
    return std::sqrt(a.x * a.x + a.y * a.y);
}
inline float distance_xy(Vec3 a, Vec3 b) {
    return length_xy(b - a);
}
inline float distance_sq_xy(Vec3 a, Vec3 b) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    return dx * dx + dy * dy;
}

inline constexpr float kPi = std::numbers::pi_v<float>;

// Angle in (-pi, pi].
inline float wrap_angle(float a) {
    a = std::fmod(a + kPi, 2 * kPi);
    if (a <= 0) {
        a += 2 * kPi;
    }
    return a - kPi;
}

// Heading of the direction from a to b on the ground.
inline float heading_to(Vec3 a, Vec3 b) {
    return std::atan2(b.y - a.y, b.x - a.x);
}

// Rotation by `heading` around +Z: the object's +X points along the heading.
inline Mat3 rotation_z(float heading) {
    const float c = std::cos(heading), s = std::sin(heading);
    Mat3 m;
    m.m = {{{c, -s, 0}, {s, c, 0}, {0, 0, 1}}};
    return m;
}

// Heading of a rotation: where its +X axis points on the ground (0 if it points straight up or down).
inline float heading_of(const Mat3& r) {
    const float x = r.m[0][0], y = r.m[1][0];
    return x == 0 && y == 0 ? 0.0f : std::atan2(y, x);
}

} // namespace oe::sim
