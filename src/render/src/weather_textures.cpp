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

std::vector<std::uint8_t> make_ripple_flipbook() {
    const std::uint32_t atlas = kRippleAtlasSize;
    const std::uint32_t cell_px = kRippleFrameSize / kRippleCells;
    std::vector<std::uint8_t> out(std::size_t{atlas} * atlas * 4, 0);
    for (std::uint32_t f = 0; f < kRippleFrames; ++f) {
        const std::uint32_t col = f % kRippleFramesPerSide;
        const std::uint32_t row = f / kRippleFramesPerSide;
        for (std::uint32_t y = 0; y < kRippleFrameSize; ++y) {
            for (std::uint32_t x = 0; x < kRippleFrameSize; ++x) {
                const std::uint32_t cx = x / cell_px;
                const std::uint32_t cy = y / cell_px;
                const std::uint32_t key = (cy * kRippleCells + cx + 1u) * 2654435761u;
                // The drop of this cell: where it lands, when in the cycle, and the chance threshold.
                const float centre_x = 0.35f + 0.3f * hash01(key + 1u);
                const float centre_y = 0.35f + 0.3f * hash01(key + 2u);
                const float offset = hash01(key + 3u);
                const float threshold = hash01(key + 4u);
                const float phase = std::fmod(static_cast<float>(f) / static_cast<float>(kRippleFrames) + offset, 1.0f);
                // Position inside the cell, 0..1.
                const float px = (static_cast<float>(x % cell_px) + 0.5f) / static_cast<float>(cell_px) - centre_x;
                const float py = (static_cast<float>(y % cell_px) + 0.5f) / static_cast<float>(cell_px) - centre_y;
                const float dist = std::sqrt(px * px + py * py);
                // A ring that spreads from the drop and fades, as the shader's former procedural one.
                const float k = (dist - phase * 0.24f) / 0.045f;
                const float ring = std::sin(k * 2.5f) * std::exp(-k * k) * (1.0f - phase) * (1.0f - phase);
                const float sx = dist > 1e-4f ? px / dist * ring : 0.0f;
                const float sy = dist > 1e-4f ? py / dist * ring : 0.0f;
                std::uint8_t* p = &out[((std::size_t{row} * kRippleFrameSize + y) * atlas +
                                        std::size_t{col} * kRippleFrameSize + x) * 4];
                p[0] = to_byte(0.5f + 0.5f * sx);
                p[1] = to_byte(0.5f + 0.5f * sy);
                p[2] = to_byte(threshold);
                p[3] = 255;
            }
        }
    }
    return out;
}

} // namespace oe::render
