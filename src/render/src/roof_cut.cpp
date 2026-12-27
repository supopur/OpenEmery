#include "oe/render/roof_cut.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace oe::render {
namespace {

// Choices to tune, in world units (62.5 to the metre).
constexpr float kLiningDepth = 1.5f;
constexpr float kFloorPart = 0.28f; // of the body's height: the sill
constexpr float kWallInset = 2;
constexpr float kBackrest = 6;      // thickness
constexpr float kHeadrest = 6;      // may stick out above the cut

constexpr std::uint32_t kNone = 0xffffffff;

std::uint32_t mix_colors(std::uint32_t a, std::uint32_t b, float t) {
    std::uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        const float x = static_cast<float>((a >> shift) & 0xff), y = static_cast<float>((b >> shift) & 0xff);
        out |= static_cast<std::uint32_t>(std::lerp(x, y, t) + 0.5f) << shift;
    }
    return out;
}

// One half being built: vertices of the source and of its cut edges are used once.
struct Half {
    RenderMesh mesh;
    std::vector<std::uint32_t> kept;
    std::unordered_map<std::uint64_t, std::uint32_t> edges;

    std::uint32_t vertex(const RenderMesh& source, std::uint32_t i) {
        if (kept[i] == kNone) {
            kept[i] = static_cast<std::uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back(source.vertices[i]);
        }
        return kept[i];
    }
    // Where the edge a-b crosses the plane; `da`, `db`: their heights over it, of opposite signs.
    std::uint32_t crossing(const RenderMesh& source, std::uint32_t a, std::uint32_t b, float da, float db) {
        if (a > b) { // the same from both triangles of the edge
            std::swap(a, b);
            std::swap(da, db);
        }
        const std::uint64_t key = (std::uint64_t{a} << 32) | b;
        const auto [it, fresh] = edges.try_emplace(key, static_cast<std::uint32_t>(mesh.vertices.size()));
        if (fresh) {
            const Vertex &va = source.vertices[a], &vb = source.vertices[b];
            const float t = da / (da - db);
            Vertex v;
            v.position = va.position + (vb.position - va.position) * t;
            const Vec3 n = va.normal * (1 - t) + vb.normal * t;
            v.normal = length(n) > 1e-4f ? normalize(n) : va.normal;
            v.uv = {std::lerp(va.uv.x, vb.uv.x, t), std::lerp(va.uv.y, vb.uv.y, t)};
            v.color = mix_colors(va.color, vb.color, t);
            mesh.vertices.push_back(v);
        }
        return it->second;
    }
    std::optional<RenderMesh> finish() {
        if (mesh.indices.empty()) {
            return std::nullopt;
        }
        mesh.bounds = compute_bounds(mesh.vertices);
        mesh.allow_lod = false; // the levels of the whole model would have its roof
        return std::move(mesh);
    }
};

std::uint32_t add_material(RenderMesh& mesh, float shade) {
    Material m;
    m.color = {shade, shade, shade * 1.1f, 1};
    m.matte = true;
    mesh.materials.push_back(m);
    return static_cast<std::uint32_t>(mesh.materials.size() - 1);
}

void close_submesh(RenderMesh& mesh, std::size_t first, std::uint32_t material) {
    if (mesh.indices.size() > first) {
        mesh.submeshes.push_back({static_cast<std::uint32_t>(first),
                                  static_cast<std::uint32_t>(mesh.indices.size() - first), material});
    }
}

// Writes geometry given in vehicle space into a mesh in its own space.
struct Builder {
    RenderMesh& mesh;
    Mat4 back;            // vehicle to mesh space
    Vec3 normal_axes[3];  // the vehicle's axes in mesh space

    Vec3 local_normal(Vec3 n) const {
        const Vec3 out = normal_axes[0] * n.x + normal_axes[1] * n.y + normal_axes[2] * n.z;
        return length(out) > 1e-6f ? normalize(out) : n;
    }
    std::uint32_t vertex(Vec3 p, Vec3 n) {
        Vertex v;
        v.position = transform_point(back, p);
        v.normal = local_normal(n);
        mesh.vertices.push_back(v);
        return static_cast<std::uint32_t>(mesh.vertices.size() - 1);
    }
    void quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n) {
        const auto i = vertex(a, n), j = vertex(b, n), k = vertex(c, n), l = vertex(d, n);
        mesh.indices.insert(mesh.indices.end(), {i, j, k, i, k, l});
    }
    void box(Vec3 a, Vec3 b) {
        quad({a.x, a.y, b.z}, {b.x, a.y, b.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}, {0, 0, 1});
        quad({a.x, a.y, a.z}, {a.x, b.y, a.z}, {b.x, b.y, a.z}, {b.x, a.y, a.z}, {0, 0, -1});
        quad({b.x, a.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {b.x, a.y, b.z}, {1, 0, 0});
        quad({a.x, b.y, a.z}, {a.x, a.y, a.z}, {a.x, a.y, b.z}, {a.x, b.y, b.z}, {-1, 0, 0});
        quad({b.x, b.y, a.z}, {a.x, b.y, a.z}, {a.x, b.y, b.z}, {b.x, b.y, b.z}, {0, 1, 0});
        quad({a.x, a.y, a.z}, {b.x, a.y, a.z}, {b.x, a.y, b.z}, {a.x, a.y, b.z}, {0, -1, 0});
    }
};

std::optional<Mat4> inverse(const Mat4& a) {
    const auto& m = a.m;
    const Vec3 c0{m[0][0], m[1][0], m[2][0]}, c1{m[0][1], m[1][1], m[2][1]}, c2{m[0][2], m[1][2], m[2][2]};
    const float det = dot(c0, cross(c1, c2));
    if (!std::isfinite(det) || std::abs(det) < 1e-9f) {
        return std::nullopt;
    }
    const std::array<Vec3, 3> rows{cross(c1, c2) * (1 / det), cross(c2, c0) * (1 / det), cross(c0, c1) * (1 / det)};
    const Vec3 t{m[0][3], m[1][3], m[2][3]};
    Mat4 out;
    for (std::size_t r = 0; r < 3; ++r) {
        out.m[r] = {rows[r].x, rows[r].y, rows[r].z, -dot(rows[r], t)};
    }
    return out;
}

// Where the mesh's triangles cross z = `height`, as seen from above.
std::vector<Vec2> outline_at(const RenderMesh& mesh, const std::vector<Vec3>& at, float height) {
    std::vector<Vec2> points;
    for (std::size_t k = 0; k + 2 < mesh.indices.size(); k += 3) {
        for (std::size_t e = 0; e < 3; ++e) {
            const std::uint32_t i = mesh.indices[k + e], j = mesh.indices[k + (e + 1) % 3];
            if (i >= at.size() || j >= at.size()) {
                continue;
            }
            const float a = at[i].z - height, b = at[j].z - height;
            if ((a < 0 && b < 0) || (a > 0 && b > 0)) {
                continue;
            }
            const float t = a == b ? 0 : a / (a - b);
            const Vec3 p = at[i] + (at[j] - at[i]) * t;
            if (std::isfinite(p.x) && std::isfinite(p.y)) {
                points.push_back({p.x, p.y});
            }
        }
    }
    return points;
}

// Convex hull, counterclockwise (monotone chain).
std::vector<Vec2> hull(std::vector<Vec2> p) {
    std::ranges::sort(p, [](Vec2 a, Vec2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    p.erase(std::unique(p.begin(), p.end()), p.end());
    if (p.size() < 3) {
        return {};
    }
    const auto turn = [](Vec2 o, Vec2 a, Vec2 b) {
        return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
    };
    std::vector<Vec2> out;
    const auto walk = [&](auto first, auto last) {
        const std::size_t start = out.size();
        for (auto it = first; it != last; ++it) {
            while (out.size() >= start + 2 && turn(out[out.size() - 2], out.back(), *it) <= 0) {
                out.pop_back();
            }
            out.push_back(*it);
        }
        out.pop_back();
    };
    walk(p.begin(), p.end());
    walk(p.rbegin(), p.rend());
    return out.size() >= 3 ? out : std::vector<Vec2>{};
}

} // namespace

RoofCut cut_roof(const RenderMesh& mesh, const Mat4& to_vehicle, float height) {
    RoofCut out;
    if (!mesh.skinned_vertices.empty() || mesh.vertices.empty() || mesh.indices.empty()) {
        return out;
    }
    std::vector<float> over(mesh.vertices.size());
    for (std::size_t i = 0; i < over.size(); ++i) {
        over[i] = transform_point(to_vehicle, mesh.vertices[i].position).z - height;
    }
    Half below, above;
    for (Half* half : {&below, &above}) {
        half->mesh.materials = mesh.materials;
        half->kept.assign(mesh.vertices.size(), kNone);
    }
    for (const Submesh& sm : mesh.submeshes) {
        const std::array<std::size_t, 2> first{below.mesh.indices.size(), above.mesh.indices.size()};
        const std::size_t end = std::min<std::size_t>(std::size_t{sm.first_index} + sm.index_count, mesh.indices.size());
        for (std::size_t k = sm.first_index; k + 2 < end; k += 3) {
            const std::array<std::uint32_t, 3> v{mesh.indices[k], mesh.indices[k + 1], mesh.indices[k + 2]};
            if (std::ranges::any_of(v, [&](std::uint32_t i) { return i >= over.size() || !std::isfinite(over[i]); })) {
                continue;
            }
            const std::array<float, 3> d{over[v[0]], over[v[1]], over[v[2]]};
            const float low = std::min({d[0], d[1], d[2]}), high = std::max({d[0], d[1], d[2]});
            for (const float side : {-1.0f, 1.0f}) {
                Half& half = side < 0 ? below : above;
                // Wholly on one side (a triangle in the plane stays below).
                if (high <= 0 || low >= 0) {
                    if ((high <= 0) == (side < 0)) {
                        for (const std::uint32_t i : v) {
                            half.mesh.indices.push_back(half.vertex(mesh, i));
                        }
                    }
                    continue;
                }
                std::array<std::uint32_t, 4> polygon{};
                std::size_t n = 0;
                for (std::size_t e = 0; e < 3; ++e) {
                    const std::size_t f = (e + 1) % 3;
                    if (d[e] * side >= 0 && n < polygon.size()) {
                        polygon[n++] = half.vertex(mesh, v[e]);
                    }
                    if (d[e] * d[f] < 0 && n < polygon.size()) {
                        polygon[n++] = half.crossing(mesh, v[e], v[f], d[e], d[f]);
                    }
                }
                for (std::size_t c = 2; c < n; ++c) {
                    half.mesh.indices.insert(half.mesh.indices.end(), {polygon[0], polygon[c - 1], polygon[c]});
                }
            }
        }
        close_submesh(below.mesh, first[0], sm.material);
        close_submesh(above.mesh, first[1], sm.material);
    }
    out.below = below.finish();
    out.above = above.finish();
    return out;
}

void add_roof_lining(RenderMesh& above) {
    if (above.vertices.empty()) {
        return;
    }
    const Vec3 centre = (above.bounds.min + above.bounds.max) * 0.5f;
    const std::size_t submeshes = above.submeshes.size(), materials = above.materials.size();
    std::vector<std::uint32_t> copy(above.vertices.size(), kNone);
    const std::size_t first = above.indices.size();
    for (std::size_t s = 0; s < submeshes; ++s) {
        const Submesh sm = above.submeshes[s];
        if (sm.material < materials && above.materials[sm.material].alpha == AlphaMode::Blend) {
            continue; // windows stay clear
        }
        for (std::size_t k = sm.first_index; k < std::size_t{sm.first_index} + sm.index_count; ++k) {
            const std::uint32_t i = above.indices[k];
            if (copy[i] == kNone) {
                Vertex v = above.vertices[i];
                Vec3 n = length(v.normal) > 1e-6f ? normalize(v.normal) : Vec3{0, 0, 1};
                if (dot(n, v.position - centre) < 0) {
                    n = n * -1;
                }
                v.position = v.position - n * kLiningDepth;
                v.normal = n * -1;
                v.color = 0xffffffff;
                copy[i] = static_cast<std::uint32_t>(above.vertices.size());
                above.vertices.push_back(v);
            }
            above.indices.push_back(copy[i]);
        }
    }
    if (above.indices.size() > first) {
        close_submesh(above, first, add_material(above, 0.025f));
    }
    above.bounds = compute_bounds(above.vertices);
    above.lods.reset();
}

void add_car_interior(RenderMesh& below, const Mat4& to_vehicle, const Aabb& body, const Aabb& cabin, float cut) {
    const auto back = inverse(to_vehicle);
    const float height = body.max.z - body.min.z;
    if (!back || below.vertices.empty() || !(height > 0)) {
        return;
    }
    std::vector<Vec3> at(below.vertices.size());
    for (std::size_t i = 0; i < at.size(); ++i) {
        at[i] = transform_point(to_vehicle, below.vertices[i].position);
    }
    const float top = cut - 1;
    const float floor = std::min(body.min.z + kFloorPart * height, top - 4);
    const std::vector<Vec2> lower = hull(outline_at(below, at, floor));
    std::vector<Vec2> ring = outline_at(below, at, top);
    // Mirrors and the like reach out further than the sides: held to the lower body's width.
    if (!lower.empty()) {
        const auto [a, b] = std::ranges::minmax_element(lower, {}, &Vec2::y);
        for (Vec2& p : ring) {
            p.y = std::clamp(p.y, a->y, b->y);
        }
    }
    ring = hull(std::move(ring));
    if (ring.empty()) {
        ring = lower;
    }
    if (ring.empty()) {
        return;
    }
    Vec2 middle{};
    for (const Vec2 p : ring) {
        middle = {middle.x + p.x / static_cast<float>(ring.size()), middle.y + p.y / static_cast<float>(ring.size())};
    }
    const auto toward = [](float v, float to) { return v + std::clamp(to - v, -kWallInset, kWallInset); };
    Vec2 low{ring[0]}, high{ring[0]};
    for (Vec2& p : ring) {
        p = {toward(p.x, middle.x), toward(p.y, middle.y)};
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }

    const Vec3 origin = transform_point(*back, {});
    Builder build{below, *back, {}};
    build.normal_axes[0] = transform_point(*back, {1, 0, 0}) - origin;
    build.normal_axes[1] = transform_point(*back, {0, 1, 0}) - origin;
    build.normal_axes[2] = transform_point(*back, {0, 0, 1}) - origin;

    std::size_t first = below.indices.size();
    const std::uint32_t centre = build.vertex({middle.x, middle.y, floor}, {0, 0, 1});
    const auto base = static_cast<std::uint32_t>(below.vertices.size());
    for (const Vec2 p : ring) {
        build.vertex({p.x, p.y, floor}, {0, 0, 1});
    }
    const auto count = static_cast<std::uint32_t>(ring.size());
    for (std::uint32_t i = 0; i < count; ++i) {
        below.indices.insert(below.indices.end(), {centre, base + i, base + (i + 1) % count});
    }
    close_submesh(below, first, add_material(below, 0.015f));

    first = below.indices.size();
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const Vec2 a = ring[i], b = ring[(i + 1) % ring.size()];
        const Vec3 along{b.x - a.x, b.y - a.y, 0};
        if (length(along) > 1e-3f) {
            build.quad({a.x, a.y, floor}, {b.x, b.y, floor}, {b.x, b.y, top}, {a.x, a.y, top},
                       normalize(cross({0, 0, 1}, along))); // inward
        }
    }
    close_submesh(below, first, add_material(below, 0.025f));

    // Seats, inside the cabin and between the walls. +x is forward.
    const float x0 = std::max(low.x, cabin.min.x), x1 = std::min(high.x, cabin.max.x);
    const float length_x = x1 - x0, width = high.y - low.y;
    if (length_x > 20 && width > 16 && top - floor > 6) {
        first = below.indices.size();
        const float cy = (low.y + high.y) * 0.5f;
        const float cushion = std::clamp(0.2f * length_x, 8.0f, 28.0f);
        const float seat_top = floor + std::min(12.0f, 0.4f * (top - floor));
        const float back_top = top - 1;
        const auto seat = [&](float x, float y, float half, bool headrest) {
            const float rear = std::max(x - cushion * 0.5f, x0 + 1 + kBackrest);
            build.box({rear, y - half, floor}, {rear + cushion, y + half, seat_top});
            build.box({rear - kBackrest, y - half, floor}, {rear, y + half, back_top});
            if (headrest) {
                build.box({rear - kBackrest + 1, y - half * 0.4f, back_top},
                          {rear - 1, y + half * 0.4f, cut + kHeadrest});
            }
        };
        const float front = x0 + 0.66f * length_x;
        seat(front, cy - 0.23f * width, 0.16f * width, true);
        seat(front, cy + 0.23f * width, 0.16f * width, true);
        seat(x0 + 0.24f * length_x, cy, 0.38f * width, false);
        close_submesh(below, first, add_material(below, 0.07f));
    }
    below.bounds = compute_bounds(below.vertices);
    below.lods.reset();
}

} // namespace oe::render
