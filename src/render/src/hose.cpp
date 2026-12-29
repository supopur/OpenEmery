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

Vec3 hose_way(std::span<const Vec3> control, std::size_t i, float curve) {
    if (control.size() < 2 || i >= control.size()) {
        return {};
    }
    const auto unit = [](Vec3 v) { return length(v) > 1e-4f ? normalize(v) : Vec3{}; };
    if (i == 0 || i + 1 == control.size()) {
        const std::size_t a = i == 0 ? 0 : i - 1;
        return unit(control[a + 1] - control[a]);
    }
    const Vec3 in = control[i] - control[i - 1], out = control[i + 1] - control[i];
    const Vec3 bend = unit(unit(in) + unit(out));
    const float a = std::sqrt(length(in)), b = std::sqrt(length(out));
    if (curve <= 0 || a < 1e-3f || b < 1e-3f) {
        return bend;
    }
    // The curve's own derivative in its middle point.
    const Vec3 smooth = unit(in * (1 / a) - (in + out) * (1 / (a + b)) + out * (1 / b));
    return unit(mix(bend, smooth, std::min(curve, 1.0f)));
}

void sample_hose_part(std::span<const Vec3> p, std::size_t first, std::size_t last, const HoseShape& shape,
                      bool dense, std::vector<HoseSample>& out) {
    out.clear();
    last = p.empty() ? 0 : std::min(last, p.size() - 1);
    const std::size_t limit = shape.samples;
    if (p.empty() || first > last || limit < 2) {
        return;
    }
    if (first == last) {
        out.push_back({p[first], static_cast<float>(first)});
        return;
    }
    float total = 0;
    for (std::size_t i = first; i < last; ++i) {
        total += distance(p[i], p[i + 1]);
    }
    const std::size_t segments = last - first;
    // Every segment gets at least one step; the rest of the limit goes by length.
    const float step =
        std::max(shape.spacing, total / static_cast<float>(limit > segments + 1 ? limit - 1 - segments : 1));
    // More points than samples: only some of them.
    const std::size_t skip = segments / (limit - 1) + (segments % (limit - 1) != 0 ? 1 : 0);
    for (std::size_t i = first; i < last && out.size() + 1 < limit; i += skip) {
        const Vec3 p1 = p[i], p2 = p[i + 1];
        const Vec3 p0 = i == 0 ? p1 + (p1 - p2) : p[i - 1];
        const Vec3 p3 = i + 2 < p.size() ? p[i + 2] : p2 + (p2 - p1);
        const float t0 = 0;
        const float t1 = t0 + std::sqrt(std::max(distance(p0, p1), 1e-3f));
        const float t2 = t1 + std::sqrt(std::max(distance(p1, p2), 1e-3f));
        const float t3 = t2 + std::sqrt(std::max(distance(p2, p3), 1e-3f));
        const float length_here = distance(p1, p2);
        const auto straight = [&] {
            const Vec3 way = normalize(p2 - p1);
            return dot(way, normalize(p1 - p0)) > 0.9995f && dot(way, normalize(p3 - p2)) > 0.9995f;
        };
        std::size_t n = 1;
        if (skip == 1 && length_here > 1e-3f && (dense || (shape.curve > 0 && !straight()))) {
            n = static_cast<std::size_t>(std::max(1.0f, std::floor(length_here / step)));
        }
        for (std::size_t k = 0; k < n && out.size() + 1 < limit; ++k) {
            const float f = static_cast<float>(k) / static_cast<float>(n);
            const float t = t1 + (t2 - t1) * f;
            const Vec3 a1 = mix(p0, p1, (t - t0) / (t1 - t0));
            const Vec3 a2 = mix(p1, p2, (t - t1) / (t2 - t1));
            const Vec3 a3 = mix(p2, p3, (t - t2) / (t3 - t2));
            const Vec3 b1 = mix(a1, a2, (t - t0) / (t2 - t0));
            const Vec3 b2 = mix(a2, a3, (t - t1) / (t3 - t1));
            const Vec3 smooth = mix(b1, b2, (t - t1) / (t2 - t1));
            out.push_back({shape.curve >= 1 ? smooth : mix(mix(p1, p2, f), smooth, std::max(shape.curve, 0.0f)),
                           static_cast<float>(i) + f});
        }
    }
    out.push_back({p[last], static_cast<float>(last)});
}

void sample_hose(std::span<const Vec3> control, float spacing, std::size_t limit, std::vector<Vec3>& out) {
    out.clear();
    if (control.empty() || limit < 2) {
        return;
    }
    // Repeated points would divide by zero.
    thread_local std::vector<Vec3> p;
    thread_local std::vector<HoseSample> samples;
    p.clear();
    for (const Vec3& c : control) {
        if (p.empty() || distance(p.back(), c) > 1.0f) {
            p.push_back(c);
        }
    }
    HoseShape shape;
    shape.spacing = spacing;
    shape.samples = static_cast<std::uint32_t>(limit);
    sample_hose_part(p, 0, p.size() - 1, shape, true, samples);
    for (const HoseSample& s : samples) {
        out.push_back(s.at);
    }
}

void build_hose(std::span<const Vec3> samples, const HoseShape& shape, std::span<Vertex> out) {
    build_hose(samples, {}, {}, shape, out);
}

void build_hose(std::span<const Vec3> samples, std::span<const HoseCross> cross_at, const HoseJoin& join,
                const HoseShape& shape, std::span<Vertex> out) {
    const std::uint32_t ring = hose_ring(shape);
    if (samples.empty() || out.size() < hose_vertex_count(shape)) {
        std::fill(out.begin(), out.end(), Vertex{});
        return;
    }
    const std::size_t used = std::min<std::size_t>(samples.size(), shape.samples);
    float total = 0;
    for (std::size_t i = 1; i < used; ++i) {
        total += distance(samples[i - 1], samples[i]);
    }
    const float per_unit = join.v_to != join.v_from && total > 0 ? (join.v_to - join.v_from) / total
                                                                 : 1 / (std::max(shape.width, 0.1f) * 4);
    // Around the ring, starting underneath, where the texture's seam is not seen.
    std::vector<Vec2> around(ring);
    for (std::uint32_t r = 0; r < ring; ++r) {
        const float a = 2 * std::numbers::pi_v<float> * static_cast<float>(r) /
                        static_cast<float>(std::max(shape.sides, 1u));
        around[r] = {-std::sin(a), -std::cos(a)};
    }
    Vec3 side{1, 0, 0}; // to the right of the way the hose runs
    float along = 0;
    for (std::size_t s = 0; s < used; ++s) {
        Vec3 at = samples[s];
        Vec3 way = samples[std::min(s + 1, used - 1)] - samples[s == 0 ? 0 : s - 1];
        if (s == 0 && length(join.first_way) > 0) {
            way = join.first_way;
        } else if (s + 1 == used && length(join.last_way) > 0) {
            way = join.last_way;
        }
        const Vec3 flat{way.y, -way.x, 0};
        if (length(flat) > 1e-3f) {
            side = normalize(flat);
        }
        if (s > 0) {
            along += distance(samples[s - 1], samples[s]);
        }
        const float v = join.v_from + along * per_unit;
        const HoseCross c = cross_at.size() >= used ? cross_at[s] : HoseCross{shape.width, 1, 0xffffffff};
        const float flatness = 1 - std::clamp(c.round, 0.0f, 1.0f);
        const float radius = c.width * 0.5f;
        const float half = radius * (1 + 0.4f * flatness); // pressed flat it is wider
        Vertex* ring_out = out.data() + s * ring;
        if (ring == 2) {
            for (std::uint32_t r = 0; r < 2; ++r) {
                ring_out[r] = {at + side * (r == 0 ? -half : half), {0, 0, 1}, {static_cast<float>(r), v}, c.color};
            }
            continue;
        }
        const float high = std::max(0.05f, radius * (1 - flatness * (1 - shape.flat_height)));
        at.z -= radius - high; // still on the ground
        // Across the tube: `side` and the direction at right angles to it and to the way.
        const Vec3 forward = length(way) > 1e-3f ? normalize(way) : Vec3{-side.y, side.x, 0};
        const Vec3 up = normalize(cross(side, forward));
        for (std::uint32_t r = 0; r < ring; ++r) {
            const Vec3 normal = flatness > 0
                                    ? normalize(side * (around[r].x * high) + up * (around[r].y * half))
                                    : side * around[r].x + up * around[r].y;
            ring_out[r] = {at + side * (around[r].x * half) + up * (around[r].y * high), normal,
                           {static_cast<float>(r) / static_cast<float>(shape.sides), v}, c.color};
        }
    }
    for (std::size_t s = used; s < shape.samples; ++s) {
        std::copy_n(out.data() + (used - 1) * ring, ring, out.data() + s * ring);
    }
}

} // namespace oe::render
