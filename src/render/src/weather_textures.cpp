#include "oe/render/weather_textures.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {

namespace {

// lowbias32, as common.glsl's hash_u32.
std::uint32_t hash_u32(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

float hash01(std::uint32_t x) {
    return static_cast<float>(hash_u32(x) >> 8) * (1.0f / 16777216.0f);
}

std::uint32_t lattice_key(int i, int j, std::uint32_t seed) {
    return static_cast<std::uint32_t>(i) * 73856093u ^ static_cast<std::uint32_t>(j) * 19349663u ^
           (seed + 1u) * 83492791u;
}

// Value noise that repeats every `cells` lattice cells over the unit square: smoothstep between
// random lattice values, like common.glsl's value_noise3.
float tiling_noise(float u, float v, int cells, std::uint32_t seed) {
    const float x = u * static_cast<float>(cells);
    const float y = v * static_cast<float>(cells);
    const float fx = std::floor(x);
    const float fy = std::floor(y);
    const float tx = x - fx;
    const float ty = y - fy;
    const float sx = tx * tx * (3.0f - 2.0f * tx);
    const float sy = ty * ty * (3.0f - 2.0f * ty);
    const int i0 = static_cast<int>(fx) % cells;
    const int j0 = static_cast<int>(fy) % cells;
    const int i1 = (i0 + 1) % cells;
    const int j1 = (j0 + 1) % cells;
    const float a = hash01(lattice_key(i0, j0, seed));
    const float b = hash01(lattice_key(i1, j0, seed));
    const float c = hash01(lattice_key(i0, j1, seed));
    const float d = hash01(lattice_key(i1, j1, seed));
    return (a + (b - a) * sx) * (1.0f - sy) + (c + (d - c) * sx) * sy;
}

std::uint8_t to_byte(float v) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

} // namespace

std::vector<std::uint8_t> make_weather_noise() {
    const std::uint32_t n = kWeatherNoiseSize;
    std::vector<std::uint8_t> out(std::size_t{n} * n * 4);
    for (std::uint32_t y = 0; y < n; ++y) {
        for (std::uint32_t x = 0; x < n; ++x) {
            // Texel centres, as the GPU samples them.
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(n);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(n);
            std::uint8_t* p = &out[(std::size_t{y} * n + x) * 4];
            p[0] = to_byte(tiling_noise(u, v, 26, 1)); // 2560 / 26 = ~98 units
            p[1] = to_byte(0.7f * tiling_noise(u, v, 11, 2) + 0.3f * tiling_noise(u, v, 51, 3));
            p[2] = to_byte(0.6f * tiling_noise(u, v, 64, 4) + 0.4f * tiling_noise(u, v, 100, 5));
            p[3] = to_byte(tiling_noise(u, v, 80, 6));
        }
    }
    return out;
}

std::vector<std::uint8_t> make_ripple_rings() {
    constexpr std::uint32_t n = kRippleTextureSize;
    struct Disc {
        float x, y, radius, clock;
    };
    // Discs thrown at random, big ones first, kept where they touch no other: the same every time.
    std::vector<Disc> discs;
    for (std::uint32_t i = 0; i < 4000 && discs.size() < 160; ++i) {
        const float share = static_cast<float>(i) / 4000.0f;
        const Disc d{hash01(i * 4u + 11u), hash01(i * 4u + 12u),
                     kRippleMaxRadius + (kRippleMinRadius - kRippleMaxRadius) * std::sqrt(share),
                     hash01(i * 4u + 13u)};
        const bool free = std::none_of(discs.begin(), discs.end(), [&](const Disc& o) {
            const float dx = d.x - o.x - std::round(d.x - o.x), dy = d.y - o.y - std::round(d.y - o.y);
            const float least = d.radius + o.radius;
            return dx * dx + dy * dy < least * least;
        });
        if (free) {
            discs.push_back(d);
        }
    }
    std::vector<std::uint8_t> out(std::size_t{n} * n * 4);
    for (std::size_t i = 0; i < out.size(); i += 4) {
        out[i + 1] = out[i + 2] = 128; // no slope
    }
    for (const Disc& d : discs) {
        const int reach = static_cast<int>(std::ceil(d.radius * static_cast<float>(n))) + 1;
        const int cx = static_cast<int>(d.x * static_cast<float>(n)),
                  cy = static_cast<int>(d.y * static_cast<float>(n));
        for (int y = cy - reach; y <= cy + reach; ++y) {
            for (int x = cx - reach; x <= cx + reach; ++x) {
                const float px = (static_cast<float>(x) + 0.5f) / static_cast<float>(n) - d.x;
                const float py = (static_cast<float>(y) + 0.5f) / static_cast<float>(n) - d.y;
                const float dist = std::sqrt(px * px + py * py);
                if (dist >= d.radius) {
                    continue;
                }
                const std::uint32_t wx = static_cast<std::uint32_t>(x) % n,
                                    wy = static_cast<std::uint32_t>(y) % n;
                std::uint8_t* p = &out[(std::size_t{wy} * n + wx) * 4];
                p[0] = to_byte(1.0f - dist / d.radius);
                p[1] = to_byte(0.5f + 0.5f * (dist > 1e-5f ? px / dist : 0.0f));
                p[2] = to_byte(0.5f + 0.5f * (dist > 1e-5f ? py / dist : 0.0f));
                p[3] = to_byte(d.clock);
            }
        }
    }
    return out;
}

} // namespace oe::render
