#pragma once
// The emission shapes of emergency lights (docs/presentation.md "Lights", "Step 8 spec"): each a
// small fixed lookup, as cheap as a spot. The shaders' copy is shaders/light_shapes.glsl; keep
// the tables the same. Unit tested here.

#include "oe/core/math.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {

// Indexed by sin(angle / 2) in eighths, which is close to even steps of the angle:
// 0, 14, 29, 44, 60, 77, 97, 122, 180 degrees.
inline constexpr float kWideLobe[9] = {0.85f, 0.9f, 1.0f, 0.92f, 0.7f, 0.35f, 0.08f, 0.0f, 0.0f};
// A light bar head, sideways: broad.
inline constexpr float kLinearSide[9] = {1.0f, 1.0f, 0.97f, 0.9f, 0.75f, 0.48f, 0.16f, 0.0f, 0.0f};
// And up and down, by the difference of the sines of the elevations, in eighths of 0.5.
inline constexpr float kLinearUp[9] = {1.0f, 0.9f, 0.66f, 0.4f, 0.2f, 0.09f, 0.03f, 0.0f, 0.0f};

inline float shape_lookup(const float (&table)[9], float u) {
    const float x = std::clamp(u, 0.0f, 1.0f) * 8;
    const int i = std::min(static_cast<int>(x), 7);
    return table[i] + (table[i + 1] - table[i]) * (x - static_cast<float>(i));
}

// How much of a wide flood lens goes towards `to` (unit, from the lamp), aimed along `axis` (unit).
inline float wide_gain(Vec3 to, Vec3 axis) {
    return shape_lookup(kWideLobe, std::sqrt(std::max(0.5f - 0.5f * dot(to, axis), 0.0f)));
}

// The same of a light bar head: wide sideways, narrow up and down (the vehicle stands level).
inline float linear_gain(Vec3 to, Vec3 axis) {
    const float a = std::hypot(to.x, to.y), b = std::hypot(axis.x, axis.y);
    const float side = a > 1e-4f && b > 1e-4f ? (to.x * axis.x + to.y * axis.y) / (a * b) : 1.0f;
    return shape_lookup(kLinearSide, std::sqrt(std::max(0.5f - 0.5f * side, 0.0f))) *
           shape_lookup(kLinearUp, std::abs(to.z - axis.z) * 2);
}

// A headlight on low beam: soft sides, weak on the road right in front of the bumper and above the
// horizon. `cone` is the cosine of its half angle.
inline float head_gain(Vec3 to, Vec3 axis, float cone) {
    const auto smooth = [](float a, float b, float v) {
        const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
        return t * t * (3 - 2 * t);
    };
    const float rise = to.z - axis.z, low = std::max(-rise, 0.0f) / 0.3f;
    return smooth(cone, 1.0f, dot(to, axis)) * (1 - smooth(0.08f, 0.4f, rise)) / (1 + low * low);
}

} // namespace oe::render
