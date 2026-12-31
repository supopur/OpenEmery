#include "oe/studio/shake.hpp"

#include <algorithm>
#include <cmath>

namespace oe::studio {
namespace {

// -1..1 of channel `channel`: two octaves.
float wobble(std::uint64_t seed, std::uint64_t channel, double x) {
    const std::uint64_t s = mix_bits(seed, channel);
    return 0.7f * smooth_noise(s, x) + 0.3f * smooth_noise(mix_bits(s, 1), x * 2.7);
}

} // namespace

std::uint64_t mix_bits(std::uint64_t seed, std::uint64_t n) {
    std::uint64_t x = seed * 0x9e3779b97f4a7c15ull + n + 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

float unit_float(std::uint64_t bits) { return static_cast<float>(bits >> 40) / 16777216.0f; }

float smooth_noise(std::uint64_t seed, double x) {
    const double base = std::floor(x);
    const auto cell = static_cast<std::int64_t>(std::clamp(base, -1e15, 1e15));
    const float f = static_cast<float>(x - base);
    const float a = unit_float(mix_bits(seed, static_cast<std::uint64_t>(cell))) * 2 - 1;
    const float b = unit_float(mix_bits(seed, static_cast<std::uint64_t>(cell + 1))) * 2 - 1;
    const float k = f * f * f * (f * (f * 6 - 15) + 10);
    return a + (b - a) * k;
}

float impact_strength(std::span<const Impact> impacts, double clip_time) {
    float sum = 0;
    for (const Impact& i : impacts) {
        const double age = clip_time - i.time;
        if (age >= 0 && age < 3) {
            sum += i.strength * static_cast<float>(std::exp(-4 * age));
        }
    }
    return std::min(sum, 4.0f);
}

Shake shake_at(std::uint64_t seed, double time, float handheld, float impact) {
    Shake s;
    if (handheld > 0) {
        const double x = time * 1.6;
        s.yaw += handheld * 0.008f * wobble(seed, 1, x);
        s.pitch += handheld * 0.006f * wobble(seed, 2, x);
        s.roll += handheld * 0.004f * wobble(seed, 3, x * 0.7);
        const float m = handheld * 2.0f; // about 3 cm
        s.move = {m * wobble(seed, 4, x * 0.8), m * wobble(seed, 5, x * 0.8), m * wobble(seed, 6, x * 0.5)};
    }
    if (impact > 0) {
        const double x = time * 18;
        s.yaw += impact * 0.025f * wobble(seed, 7, x);
        s.pitch += impact * 0.03f * wobble(seed, 8, x);
        s.roll += impact * 0.02f * wobble(seed, 9, x);
        const float m = impact * 6.0f;
        s.move.x += m * wobble(seed, 10, x);
        s.move.y += m * wobble(seed, 11, x);
    }
    return s;
}

} // namespace oe::studio
