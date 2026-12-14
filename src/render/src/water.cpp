#include "oe/render/water.hpp"

#include "oe/render/math.hpp"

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

namespace {

// Twice the signed area of triangle (a, b, c) in XY; positive if counter-clockwise.
double cross2(const Vec3& a, const Vec3& b, const Vec3& c) {
    return (static_cast<double>(b.x) - a.x) * (static_cast<double>(c.y) - a.y) -
           (static_cast<double>(b.y) - a.y) * (static_cast<double>(c.x) - a.x);
}

bool inside_triangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) {
    // Counter-clockwise triangle: inside or on an edge if left of (or on) all three edges.
    return cross2(a, b, p) >= 0 && cross2(b, c, p) >= 0 && cross2(c, a, p) >= 0;
}

} // namespace

std::vector<std::uint32_t> triangulate_polygon(std::span<const Vec3> points) {
    std::vector<std::uint32_t> out;
    // Distinct consecutive points (the last may repeat the first).
    std::vector<std::uint32_t> ring;
    ring.reserve(points.size());
    for (std::uint32_t i = 0; i < points.size(); ++i) {
        const Vec3& p = points[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
            continue;
        }
        if (!ring.empty() && points[ring.back()].x == p.x && points[ring.back()].y == p.y) {
            continue;
        }
        ring.push_back(i);
    }
    while (ring.size() > 1 && points[ring.front()].x == points[ring.back()].x &&
           points[ring.front()].y == points[ring.back()].y) {
        ring.pop_back();
    }
    if (ring.size() < 3) {
        return out;
    }
    double area = 0;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const Vec3& a = points[ring[i]];
        const Vec3& b = points[ring[(i + 1) % ring.size()]];
        area += static_cast<double>(a.x) * b.y - static_cast<double>(b.x) * a.y;
    }
    if (area == 0) {
        return out;
    }
    if (area < 0) {
        std::reverse(ring.begin(), ring.end()); // counter-clockwise from here on
    }
    out.reserve((ring.size() - 2) * 3);
    // Ear clipping: a convex corner whose triangle holds no other corner is cut off.
    std::size_t misses = 0;
    std::size_t i = 0;
    while (ring.size() > 3 && misses < ring.size()) {
        const std::size_t n = ring.size();
        const std::size_t ia = (i + n - 1) % n, ib = i % n, ic = (i + 1) % n;
        const Vec3& a = points[ring[ia]];
        const Vec3& b = points[ring[ib]];
        const Vec3& c = points[ring[ic]];
        const double turn = cross2(a, b, c);
        bool ear = turn > 0;
        for (std::size_t k = 0; ear && k < n; ++k) {
            if (k == ia || k == ib || k == ic) {
                continue;
            }
            const Vec3& p = points[ring[k]];
            if ((p.x == a.x && p.y == a.y) || (p.x == b.x && p.y == b.y) || (p.x == c.x && p.y == c.y)) {
                continue;
            }
            ear = !inside_triangle(p, a, b, c);
        }
        if (ear || turn == 0) {
            // A collinear corner is dropped without a triangle.
            if (turn != 0) {
                out.insert(out.end(), {ring[ia], ring[ib], ring[ic]});
            }
            ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(ib));
            misses = 0;
            i = ib == 0 ? 0 : ib - 1;
        } else {
            ++misses;
            ++i;
        }
    }
    if (ring.size() == 3 && cross2(points[ring[0]], points[ring[1]], points[ring[2]]) > 0) {
        out.insert(out.end(), {ring[0], ring[1], ring[2]});
    }
    return out;
}

RenderMesh build_water_mesh(std::span<const Vec3> points, float texture_size) {
    RenderMesh mesh;
    mesh.materials.resize(1);
    const auto indices = triangulate_polygon(points);
    if (indices.empty()) {
        return mesh;
    }
    // Only the points the triangles use, renumbered.
    std::vector<std::uint32_t> remap(points.size(), 0xffffffffu);
    const float inv = texture_size > 0 ? 1.0f / texture_size : 1.0f;
    for (const std::uint32_t i : indices) {
        if (remap[i] == 0xffffffffu) {
            remap[i] = static_cast<std::uint32_t>(mesh.vertices.size());
            Vertex v;
            v.position = points[i];
            v.normal = {0, 0, 1};
            v.uv = {points[i].x * inv, points[i].y * inv};
            mesh.vertices.push_back(v);
        }
        mesh.indices.push_back(remap[i]);
    }
    mesh.submeshes.push_back({0, static_cast<std::uint32_t>(mesh.indices.size()), 0});
    mesh.bounds = compute_bounds(mesh.vertices);
    return mesh;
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
