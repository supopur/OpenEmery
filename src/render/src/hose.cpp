#include "oe/render/hose.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::render {
namespace {

Vec3 mix(Vec3 a, Vec3 b, float t) {
    return a + (b - a) * t;
}

float distance(Vec3 a, Vec3 b) {
    return length(b - a);
}

} // namespace

std::uint32_t hose_ring(const HoseShape& shape) {
    return shape.sides < 3 ? 2 : shape.sides + 1; // the tube's seam vertex twice, for u
}

std::size_t hose_vertex_count(const HoseShape& shape) {
    return static_cast<std::size_t>(shape.samples) * hose_ring(shape);
}

std::vector<std::uint32_t> hose_indices(const HoseShape& shape) {
    const std::uint32_t ring = hose_ring(shape);
    std::vector<std::uint32_t> out;
    out.reserve(static_cast<std::size_t>(shape.samples - 1) * (ring - 1) * 6);
    for (std::uint32_t s = 0; s + 1 < shape.samples; ++s) {
        for (std::uint32_t r = 0; r + 1 < ring; ++r) {
            const std::uint32_t a = s * ring + r, b = a + 1, c = a + ring + 1, d = a + ring;
            out.insert(out.end(), {a, b, c, a, c, d});
        }
    }
    return out;
}

void sample_hose(std::span<const Vec3> control, float spacing, std::size_t limit, std::vector<Vec3>& out) {
    out.clear();
    if (control.empty() || limit < 2) {
        return;
    }
    // Repeated points would divide by zero.
    thread_local std::vector<Vec3> p;
    p.clear();
    float total = 0;
    for (const Vec3& c : control) {
        if (p.empty() || distance(p.back(), c) > 1.0f) {
            total += p.empty() ? 0 : distance(p.back(), c);
            p.push_back(c);
        }
    }
    if (p.size() < 2) {
        out.push_back(p.front());
        return;
    }
    const std::size_t segments = p.size() - 1;
    // Every segment gets at least one step; the rest of the limit goes by length.
    const float step = std::max(spacing, total / static_cast<float>(limit > segments + 1 ? limit - 1 - segments : 1));
    for (std::size_t i = 0; i < segments && out.size() + 1 < limit; ++i) {
        const Vec3 p1 = p[i], p2 = p[i + 1];
        const Vec3 p0 = i == 0 ? p1 + (p1 - p2) : p[i - 1];
        const Vec3 p3 = i + 2 < p.size() ? p[i + 2] : p2 + (p2 - p1);
        const float t0 = 0;
        const float t1 = t0 + std::sqrt(distance(p0, p1));
        const float t2 = t1 + std::sqrt(distance(p1, p2));
        const float t3 = t2 + std::sqrt(distance(p2, p3));
        const auto n = static_cast<std::size_t>(std::max(1.0f, std::floor(distance(p1, p2) / step)));
        for (std::size_t k = 0; k < n && out.size() + 1 < limit; ++k) {
            const float t = t1 + (t2 - t1) * static_cast<float>(k) / static_cast<float>(n);
            const Vec3 a1 = mix(p0, p1, (t - t0) / (t1 - t0));
            const Vec3 a2 = mix(p1, p2, (t - t1) / (t2 - t1));
            const Vec3 a3 = mix(p2, p3, (t - t2) / (t3 - t2));
            const Vec3 b1 = mix(a1, a2, (t - t0) / (t2 - t0));
            const Vec3 b2 = mix(a2, a3, (t - t1) / (t3 - t1));
            out.push_back(mix(b1, b2, (t - t1) / (t2 - t1)));
        }
    }
    out.push_back(p.back());
}

void build_hose(std::span<const Vec3> samples, const HoseShape& shape, std::span<Vertex> out) {
    const std::uint32_t ring = hose_ring(shape);
    if (samples.empty() || out.size() < hose_vertex_count(shape)) {
        std::fill(out.begin(), out.end(), Vertex{});
        return;
    }
    const std::size_t used = std::min<std::size_t>(samples.size(), shape.samples);
    const float radius = shape.width * 0.5f;
    Vec3 side{1, 0, 0}; // to the right of the way the hose runs
    float along = 0;
    for (std::size_t s = 0; s < shape.samples; ++s) {
        const std::size_t i = std::min<std::size_t>(s, used - 1);
        const Vec3 at = samples[i];
        const Vec3 way = samples[std::min(i + 1, used - 1)] - samples[i == 0 ? 0 : i - 1];
        const Vec3 flat{way.y, -way.x, 0};
        if (length(flat) > 1e-3f) {
            side = normalize(flat);
        }
        if (s > 0 && s < used) {
            along += distance(samples[s - 1], samples[s]);
        }
        const float v = along / (shape.width * 4);
        Vertex* ring_out = out.data() + s * ring;
        if (ring == 2) {
            for (std::uint32_t r = 0; r < 2; ++r) {
                ring_out[r] = {at + side * (r == 0 ? -radius : radius), {0, 0, 1},
                               {static_cast<float>(r), v}, 0xffffffff};
            }
            continue;
        }
        // Across the tube: `side` and the direction at right angles to it and to the way.
        const Vec3 forward = length(way) > 1e-3f ? normalize(way) : Vec3{-side.y, side.x, 0};
        const Vec3 up = normalize(cross(side, forward));
        for (std::uint32_t r = 0; r < ring; ++r) {
            // Starts underneath, where the texture's seam is not seen.
            const float a = 2 * std::numbers::pi_v<float> * static_cast<float>(r) / static_cast<float>(shape.sides);
            const Vec3 normal = side * -std::sin(a) - up * std::cos(a);
            ring_out[r] = {at + normal * radius, normal,
                           {static_cast<float>(r) / static_cast<float>(shape.sides), v}, 0xffffffff};
        }
    }
}

} // namespace oe::render
