#pragma once
// Camera shake as a function of time only: the same seed and time give the same picture, on every
// platform.

#include "oe/core/math.hpp"
#include "oe/studio/project.hpp"

#include <cstdint>
#include <span>

namespace oe::studio {

// Bits mixed well from a seed and a number.
std::uint64_t mix_bits(std::uint64_t seed, std::uint64_t n);
float unit_float(std::uint64_t bits); // 0..1

// Smooth noise in -1..1 with about one change of direction per unit of `x`.
float smooth_noise(std::uint64_t seed, double x);

struct Shake {
    float yaw = 0, pitch = 0, roll = 0; // radians
    Vec3 move;                          // world units: right, up, forward of the camera
};

// What is left of the impacts at `clip_time`.
float impact_strength(std::span<const Impact> impacts, double clip_time);
// `handheld`: 1 is an ordinary hand; `impact`: from impact_strength.
Shake shake_at(std::uint64_t seed, double time, float handheld, float impact);

} // namespace oe::studio
