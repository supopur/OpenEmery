#include "oe/render/water.hpp"

#include "oe/render/math.hpp"
#include "oe/model/liquid.hpp"

#include <utility>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::render {

const char* to_string(WaterQuality quality) {
    switch (quality) {
    case WaterQuality::Off: return "off";
    case WaterQuality::Low: return "low";
    case WaterQuality::High: return "high";
    }
    return "?";
}

std::vector<std::uint32_t> triangulate_polygon(std::span<const Vec3> points) {
    return model::triangulate_polygon(points);
}

static RenderMesh mesh_from_surface(model::WaterSurface surface, float texture_size) {
    RenderMesh mesh;
    mesh.materials.resize(1);
    mesh.indices = std::move(surface.indices);
    mesh.vertices.reserve(surface.vertices.size());
    for (const auto& p : surface.vertices) {
        Vertex v;
        v.position = p;
        v.normal = {0, 0, 1};
        mesh.vertices.push_back(v);
    }
    if (mesh.indices.empty()) {
        return mesh;
    }
    const float inv = texture_size > 0 ? 1.0f / texture_size : 1.0f;
    for (Vertex& v : mesh.vertices) {
        v.uv = {v.position.x * inv, v.position.y * inv};
    }
    mesh.submeshes.push_back({0, static_cast<std::uint32_t>(mesh.indices.size()), 0});
    mesh.bounds = compute_bounds(mesh.vertices);
    return mesh;
}

RenderMesh build_water_mesh(std::span<const Vec3> points, float texture_size) {
    return mesh_from_surface(model::water_surface(points), texture_size);
}

RenderMesh build_water_mesh(const model::MapEntity& liquid, float texture_size) {
    return mesh_from_surface(model::liquid_surface(liquid), texture_size);
}

model::Image build_wave_normal_map(std::uint32_t size, std::uint32_t seed) {
    model::Image img;
    if (size == 0 || (size & (size - 1)) != 0) {
        return img;
    }
    // A sum of cosine waves whose wave vectors have whole-number components, so the
    // image repeats seamlessly. Amplitudes fall with frequency like a wind-sea
    // spectrum; directions spread around one main wind direction.
    struct Wave {
        float kx, ky, amplitude, phase;
    };
    std::uint32_t state = seed * 747796405u + 2891336453u;
    auto random = [&] { // 0..1
        state = state * 747796405u + 2891336453u;
        std::uint32_t w = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
        return static_cast<float>((w >> 22u) ^ w) / 4294967296.0f;
    };
    constexpr float kPi = std::numbers::pi_v<float>;
    std::vector<Wave> waves;
    for (int octave = 0; octave < 5; ++octave) {
        const float base = 2.0f * static_cast<float>(1 << octave); // cycles per tile
        for (int k = 0; k < 6; ++k) {
            const float angle = 0.6f + (random() - 0.5f) * 2.4f; // radians around the wind direction
            const float freq = base * (0.8f + 0.6f * random());
            Wave w;
            w.kx = std::round(freq * std::cos(angle));
            w.ky = std::round(freq * std::sin(angle));
            if (w.kx == 0 && w.ky == 0) {
                w.kx = 1;
            }
            const float f = std::sqrt(w.kx * w.kx + w.ky * w.ky);
            w.amplitude = 1.0f / std::pow(f, 1.6f);
            w.phase = random() * 2 * kPi;
            waves.push_back(w);
        }
    }
    const std::size_t n = std::size_t{size} * size;
    std::vector<float> height(n), gx(n), gy(n);
    float hmin = 1e30f, hmax = -1e30f, gmax = 1e-6f;
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(size);
            const float v = static_cast<float>(y) / static_cast<float>(size);
            float h = 0, dx = 0, dy = 0;
            for (const Wave& w : waves) {
                const float a = 2 * kPi * (w.kx * u + w.ky * v) + w.phase;
                h += w.amplitude * std::cos(a);
                const float s = -w.amplitude * std::sin(a) * 2 * kPi;
                dx += s * w.kx; // per tile width
                dy += s * w.ky;
            }
            const std::size_t i = std::size_t{y} * size + x;
            height[i] = h;
            gx[i] = dx;
            gy[i] = dy;
            hmin = std::min(hmin, h);
            hmax = std::max(hmax, h);
            gmax = std::max(gmax, std::max(std::abs(dx), std::abs(dy)));
        }
    }
    img.width = img.height = size;
    img.rgba.resize(n * 4);
    // Slopes scaled so the steepest reaches about 45 degrees; the shader scales them further.
    const float slope = 1.0f / gmax;
    auto unorm = [](float v) {
        return static_cast<std::uint8_t>(std::clamp(std::lround((v * 0.5f + 0.5f) * 255.0f), 0L, 255L));
    };
    for (std::size_t i = 0; i < n; ++i) {
        const Vec3 normal = normalize(Vec3{-gx[i] * slope, -gy[i] * slope, 1});
        img.rgba[i * 4 + 0] = unorm(normal.x);
        img.rgba[i * 4 + 1] = unorm(normal.y);
        img.rgba[i * 4 + 2] = unorm(normal.z);
        img.rgba[i * 4 + 3] = static_cast<std::uint8_t>(
            std::clamp(std::lround((height[i] - hmin) / std::max(hmax - hmin, 1e-6f) * 255.0f), 0L, 255L));
    }
    return img;
}

HeightTexture build_height_texture(const model::Heightfield& field) {
    HeightTexture t;
    if (field.width == 0 || field.height == 0 || field.heights.size() != std::size_t{field.width} * field.height) {
        return t;
    }
    float lo = 1e30f, hi = -1e30f;
    for (const float h : field.heights) {
        lo = std::min(lo, h);
        hi = std::max(hi, h);
    }
    t.width = field.width;
    t.height = field.height;
    t.offset = lo;
    t.scale = std::max(hi - lo, 1e-3f);
    t.origin = field.origin;
    t.spacing = field.spacing;
    t.values.resize(field.heights.size());
    for (std::size_t i = 0; i < field.heights.size(); ++i) {
        t.values[i] = static_cast<std::uint16_t>(
            std::clamp(std::lround((field.heights[i] - lo) / t.scale * 65535.0f), 0L, 65535L));
    }
    return t;
}

} // namespace oe::render
