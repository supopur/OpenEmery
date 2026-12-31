#include "oe/model/liquid.hpp"

#include <algorithm>
#include <cmath>

namespace oe::model {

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
void fill_bands(std::span<const Vec3> points, WaterSurface& mesh) {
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
            mesh.indices.push_back(static_cast<std::uint32_t>(mesh.vertices.size()));
            mesh.vertices.push_back(p);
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

WaterSurface water_surface(std::span<const Vec3> points) {
    WaterSurface mesh;
    std::vector<Vec3> outline;
    outline.reserve(points.size());
    for (const Vec3& p : points) {
        if (std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z)) {
            outline.push_back(p);
        }
    }
    if (crosses_itself(outline)) {
        fill_bands(outline, mesh);
    } else {
        // Only the points the triangles use, renumbered.
        std::vector<std::uint32_t> remap(outline.size(), 0xffffffffu);
        for (const std::uint32_t i : triangulate_polygon(outline)) {
            if (remap[i] == 0xffffffffu) {
                remap[i] = static_cast<std::uint32_t>(mesh.vertices.size());
                mesh.vertices.push_back(outline[i]);
            }
            mesh.indices.push_back(remap[i]);
        }
    }
    if (!mesh.vertices.empty()) {
        mesh.low = mesh.high = mesh.vertices.front();
        for (const Vec3 p : mesh.vertices) {
            mesh.low = {std::min(p.x, mesh.low.x), std::min(p.y, mesh.low.y), std::min(p.z, mesh.low.z)};
            mesh.high = {std::max(p.x, mesh.high.x), std::max(p.y, mesh.high.y), std::max(p.z, mesh.high.z)};
        }
    }
    return mesh;
}

WaterSurface liquid_surface(const MapEntity& liquid) {
    if (!liquid.area) return {};
    if (liquid.widths.empty()) return water_surface(liquid.area->points);
    if (liquid.widths.size() != 2) return {};
    const float width = liquid.widths[0] + liquid.widths[1];
    if (!(width > 0) || !std::isfinite(width)) return {};

    // Keep an explicit centre vertex at each station. Splitting each half
    // independently preserves every authored height even at a sloping bend.
    std::vector<Vec3> path;
    for (const Vec3 p : liquid.area->points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return {};
        if (path.empty() || path.back().x != p.x || path.back().y != p.y) path.push_back(p);
    }
    if (path.size() < 2) return {};
    const auto normal = [&](std::size_t i) {
        const float dx = path[i + 1].x - path[i].x, dy = path[i + 1].y - path[i].y;
        const float len = std::hypot(dx, dy);
        return Vec2{-dy / len, dx / len};
    };
    WaterSurface mesh;
    mesh.low = mesh.high = path.front();
    const auto triangle = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        const double turn = cross2(mesh.vertices[a], mesh.vertices[b], mesh.vertices[c]);
        if (turn < 0) std::swap(b, c);
        if (turn != 0) mesh.indices.insert(mesh.indices.end(), {a, b, c});
    };
    Vec2 previous = normal(0);
    for (std::size_t i = 0; i < path.size(); ++i) {
        const Vec2 next = i + 1 < path.size() ? normal(i) : previous;
        const float x = previous.x + next.x, y = previous.y + next.y;
        const float len = std::hypot(x, y);
        const float dx = width * (len > 0 ? x / len : next.x);
        const float dy = width * (len > 0 ? y / len : next.y);
        previous = next;
        const Vec3 p = path[i];
        const auto start = static_cast<std::uint32_t>(mesh.vertices.size());
        for (const Vec3 v : {Vec3{p.x - dx, p.y - dy, p.z}, p, Vec3{p.x + dx, p.y + dy, p.z}}) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y)) return {};
            mesh.vertices.push_back(v);
            mesh.low = {std::min(v.x, mesh.low.x), std::min(v.y, mesh.low.y), std::min(v.z, mesh.low.z)};
            mesh.high = {std::max(v.x, mesh.high.x), std::max(v.y, mesh.high.y), std::max(v.z, mesh.high.z)};
        }
        if (i == 0) continue;
        for (auto k : {start, start + 1}) {
            triangle(k - 3, k, k + 1);
            triangle(k - 3, k + 1, k - 2);
        }
    }
    return mesh;
}

std::optional<float> WaterSurface::height(float x, float y) const {
    if (!(low.x <= x && x <= high.x && low.y <= y && y <= high.y)) return std::nullopt;
    const Vec3 point{x, y, 0};
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const auto& a = vertices[indices[i]];
        const auto& b = vertices[indices[i + 1]];
        const auto& c = vertices[indices[i + 2]];
        const double u = cross2(b, c, point);
        if (u < 0) continue;
        const double v = cross2(c, a, point);
        if (v < 0) continue;
        const double w = cross2(a, b, point);
        if (w >= 0 && u + v + w > 0) {
            return static_cast<float>((u * a.z + v * b.z + w * c.z) / (u + v + w));
        }
    }
    return std::nullopt;
}

} // namespace oe::model
