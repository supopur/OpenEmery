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

// A headlight on low beam, as it shows on a wall: brightest just under a sharp cut-off at the lamp's
// height (which steps up to the right, right-hand traffic), fading downwards so the road near the
// bumper is not burnt out, a hot spot ahead in a wide soft spread, a little stray light above.
// `axis` is level with the vehicle; `cone` is the cosine of the half angle.
inline float head_gain(Vec3 to, Vec3 axis, float cone) {
    const auto smooth = [](float a, float b, float v) {
        const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
        return t * t * (3 - 2 * t);
    };
    const float side = std::max(1 - (1 - dot(to, axis)) / (1 - cone), 0.0f);
    const float per_ahead = 1 / std::max(to.x * axis.x + to.y * axis.y, 1e-3f);
    const float x = (to.y * axis.x - to.x * axis.y) * per_ahead; // to the left
    const float y = (to.z - axis.z) * per_ahead;                 // up
    const float cut = -0.01f + std::clamp(-0.27f * x, 0.0f, 0.05f);
    const float low = std::max(cut - y, 0.0f) / 0.1f;
    const float under = (1 - smooth(cut - 0.02f, cut + 0.02f, y)) / (1 + low * low);
    const float stray = 0.05f * (1 - smooth(cut + 0.05f, cut + 0.35f, y));
    // No hot spot in the wide cone of the fog mode (cluster_expand.comp).
    const float hot = std::clamp((cone - 0.65f) * 7, 0.0f, 1.0f) * 1.6f / (1 + 70 * x * x + 1.5f * low * low);
    return side * (0.6f + hot) * std::max(under, stray);
}

// How far headlights have gone over to fog lamps (0 low beam, 1 fog) for the weather, each 0..1:
// any real fog or snow, or heavy rain.
inline float headlight_fog(float fog, float snow, float rain) {
    return std::clamp(std::max({(fog - 0.1f) * 3, (snow - 0.1f) * 2, (rain - 0.5f) * 2.5f}), 0.0f, 1.0f);
}

} // namespace oe::render
