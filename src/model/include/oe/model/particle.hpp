#pragma once

#include "oe/core/math.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace oe::model {

// Piecewise linear values at equal intervals over one particle's lifetime.
struct ParticleCurve {
    std::array<float, 16> values{};
    unsigned count = 2;

    float sample(float t) const {
        const float at = t * static_cast<float>(count - 1);
        const auto i = static_cast<unsigned>(at);
        if (i >= count - 1) return values[count - 1];
        return values[i] + (values[i + 1] - values[i]) * (at - static_cast<float>(i));
    }
};

struct ParticleLayer {
    std::string texture;
    float rate = 0, lifetime = 0, lifetime_variation = 0;
    float delay = 0, restart = -1;
    std::uint32_t limit = 0;
    int detail = 1, shape = 0, alignment = 0, collision = 0;
    bool continuous = true, prewarm = false, additive = false, haze = false, world = false;
    bool flip_u = false, flip_v = false, random_angle = false;
    Vec3 center, radius, direction, spread, gravity;
    float speed_variation = 0, size_variation = 0, end_variation = 0;
    float spin = 0, spin_end = 0, spin_variation = 0, spin_end_variation = 0;
    ParticleCurve size, speed;
    std::array<ParticleCurve, 4> color;
};

using ParticleEffect = std::vector<ParticleLayer>;

} // namespace oe::model
