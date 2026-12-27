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

// Whether two edges of the closed outline cross each other (touching does not count).
bool crosses_itself(std::span<const Vec3> points) {
    const std::size_t n = points.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec3 &a = points[i], &b = points[(i + 1) % n];
        for (std::size_t j = i + 2; j < n; ++j) {
            const Vec3 &c = points[j], &d = points[(j + 1) % n];
            if (cross2(a, b, c) * cross2(a, b, d) < 0 && cross2(c, d, a) * cross2(c, d, b) < 0) {
                return true;
            }
        }
    }
    return false;
}

// Fills an outline that crosses itself (even-odd rule), which ear clipping cannot: it is cut
// into horizontal bands at every corner and crossing, and each band's inside is made of
// trapezoids. Heights follow the edges.
void fill_bands(std::span<const Vec3> points, RenderMesh& mesh) {
    const std::size_t n = points.size();
    std::vector<double> ys;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec3 &a = points[i], &b = points[(i + 1) % n];
        ys.push_back(a.y);
        for (std::size_t j = i + 2; j < n; ++j) {
            const Vec3 &c = points[j], &d = points[(j + 1) % n];
            const double sc = cross2(a, b, c), sd = cross2(a, b, d);
            if (sc * sd < 0 && cross2(c, d, a) * cross2(c, d, b) < 0) {
                ys.push_back(c.y + (static_cast<double>(d.y) - c.y) * (sc / (sc - sd)));
            }
        }
    }
    std::sort(ys.begin(), ys.end());
    ys.erase(std::unique(ys.begin(), ys.end()), ys.end());

    struct Side {
        double mid;
        Vec3 low, high; // where the edge meets the band's bottom and top
    };
    std::vector<Side> sides;
    auto triangle = [&](const Vec3& a, const Vec3& b, const Vec3& c) {
        if (cross2(a, b, c) <= 0) {
            return; // the two sides meet in this corner
        }
        for (const Vec3& p : {a, b, c}) {
            Vertex v;
            v.position = p;
            v.normal = {0, 0, 1};
            mesh.indices.push_back(static_cast<std::uint32_t>(mesh.vertices.size()));
            mesh.vertices.push_back(v);
        }
    };
    for (std::size_t band = 0; band + 1 < ys.size(); ++band) {
        const double y0 = ys[band], y1 = ys[band + 1], ym = (y0 + y1) / 2;
        sides.clear();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec3 &a = points[i], &b = points[(i + 1) % n];
            if ((a.y < ym) == (b.y < ym)) {
                continue;
            }
            auto at = [&](double y) {
                const double t = std::clamp((y - a.y) / (static_cast<double>(b.y) - a.y), 0.0, 1.0);
                return Vec3{static_cast<float>(a.x + (static_cast<double>(b.x) - a.x) * t), static_cast<float>(y),
                            static_cast<float>(a.z + (static_cast<double>(b.z) - a.z) * t)};
            };
            sides.push_back({at(ym).x, at(y0), at(y1)});
        }
        std::sort(sides.begin(), sides.end(), [](const Side& a, const Side& b) { return a.mid < b.mid; });
        for (std::size_t i = 0; i + 1 < sides.size(); i += 2) {
            const Side &left = sides[i], &right = sides[i + 1];
            triangle(left.low, right.low, right.high);
            triangle(left.low, right.high, left.high);
        }
    }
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
    std::vector<Vec3> outline;
    outline.reserve(points.size());
    for (const Vec3& p : points) {
        if (std::isfinite(p.x) && std::isfinite(p.y)) {
            outline.push_back(p);
        }
    }
    if (crosses_itself(outline)) {
        // Some rivers of the base game do (campaign "river1").
        fill_bands(outline, mesh);
    } else {
        // Only the points the triangles use, renumbered.
        std::vector<std::uint32_t> remap(outline.size(), 0xffffffffu);
        for (const std::uint32_t i : triangulate_polygon(outline)) {
            if (remap[i] == 0xffffffffu) {
                remap[i] = static_cast<std::uint32_t>(mesh.vertices.size());
                Vertex v;
                v.position = outline[i];
                v.normal = {0, 0, 1};
                mesh.vertices.push_back(v);
            }
            mesh.indices.push_back(remap[i]);
        }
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
