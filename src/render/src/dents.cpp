#include "oe/render/dents.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace oe::render {
namespace {

// Choices to tune, in world units (62.5 to the metre); the shape of a dent is in model/dents.cpp.
constexpr float kMaxEdge = 4;           // longer edges in the crumpled metal are split
constexpr float kMaxEdgeFar = 9;        // and these where it is only pushed
constexpr int kMaxPasses = 7;           // each halves the edges
constexpr std::size_t kMaxVertices = 60000;
constexpr float kWheelLoose = 5;        // a wheel pushed this far still stands straight
constexpr float kWheelBroken = 26;      // and from here its suspension is broken
constexpr float kWheelLean = 0.62f;     // radians, then
constexpr float kWheelTurn = 0.7f;      // radians, then, of the front wheels; the rear turn a third
constexpr float kWheelHalfWidth = 5;
constexpr float kWheelOff = 21;         // the wheel pushed furthest comes off from here

// Inverse of any affine placement; nothing if it flattens.
std::optional<Mat4> inverse_affine(const Mat4& a) {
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

std::uint32_t mix_colors(std::uint32_t a, std::uint32_t b) {
    std::uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        out |= ((((a >> shift) & 0xff) + ((b >> shift) & 0xff)) / 2) << shift;
    }
    return out;
}

// Splits long edges near the dents. Whether an edge is split follows from its two ends alone, so
// both triangles of it agree, also across a seam or in another part: no cracks.
void split_edges(RenderMesh& mesh, const Mat4& to_vehicle, std::span<const Dent> dents) {
    std::vector<Vec3> at(mesh.vertices.size());
    for (std::size_t i = 0; i < at.size(); ++i) {
        at[i] = transform_point(to_vehicle, mesh.vertices[i].position);
    }
    const auto wanted = [&](std::uint32_t a, std::uint32_t b) {
        const float l = length(at[a] - at[b]);
        if (!(l > kMaxEdge)) {
            return false;
        }
        const Vec3 middle = (at[a] + at[b]) * 0.5f;
        return std::ranges::any_of(dents, [&](const Dent& d) {
            if (!model::dent_usable(d)) {
                return false;
            }
            const float away = length(middle - d.point) - l * 0.5f;
            const float radius = model::dent_radius(d);
            return away < radius * 1.2f || (l > kMaxEdgeFar && away < std::max(radius, model::kDentReach * d.depth));
        });
    };
    std::vector<std::uint32_t> indices;
    for (int pass = 0; pass < kMaxPasses && mesh.vertices.size() < kMaxVertices; ++pass) {
        std::unordered_map<std::uint64_t, std::uint32_t> middles;
        constexpr std::uint32_t kNone = 0xffffffff;
        const auto split = [&](std::uint32_t a, std::uint32_t b) {
            if (!wanted(a, b)) {
                return kNone;
            }
            const std::uint64_t key = (std::uint64_t{std::min(a, b)} << 32) | std::max(a, b);
            const auto [it, fresh] = middles.try_emplace(key, static_cast<std::uint32_t>(mesh.vertices.size()));
            if (fresh) {
                const Vertex va = mesh.vertices[a], vb = mesh.vertices[b];
                Vertex v;
                v.position = (va.position + vb.position) * 0.5f;
                const Vec3 n = va.normal + vb.normal;
                v.normal = length(n) > 1e-4f ? normalize(n) : va.normal;
                v.uv = {(va.uv.x + vb.uv.x) * 0.5f, (va.uv.y + vb.uv.y) * 0.5f};
                v.color = mix_colors(va.color, vb.color);
                mesh.vertices.push_back(v);
                at.push_back((at[a] + at[b]) * 0.5f);
            }
            return it->second;
        };
        indices.clear();
        indices.reserve(mesh.indices.size() * 2);
        for (Submesh& sm : mesh.submeshes) {
            const auto first = static_cast<std::uint32_t>(indices.size());
            const auto add = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
                indices.insert(indices.end(), {a, b, c});
            };
            for (std::uint32_t k = 0; k + 2 < sm.index_count; k += 3) {
                std::array<std::uint32_t, 3> v{mesh.indices[sm.first_index + k], mesh.indices[sm.first_index + k + 1],
                                               mesh.indices[sm.first_index + k + 2]};
                std::array<std::uint32_t, 3> m{split(v[0], v[1]), split(v[1], v[2]), split(v[2], v[0])};
                const auto count = std::ranges::count_if(m, [&](std::uint32_t i) { return i != kNone; });
                if (count == 0) {
                    add(v[0], v[1], v[2]);
                    continue;
                }
                if (count == 3) {
                    add(v[0], m[0], m[2]);
                    add(m[0], v[1], m[1]);
                    add(m[2], m[1], v[2]);
                    add(m[0], m[1], m[2]);
                    continue;
                }
                // Turned so that the first edge is split and, of two, the last is not.
                while (m[0] == kNone || (count == 2 && m[2] != kNone)) {
                    std::ranges::rotate(v, v.begin() + 1);
                    std::ranges::rotate(m, m.begin() + 1);
                }
                if (count == 1) {
                    add(v[0], m[0], v[2]);
                    add(m[0], v[1], v[2]);
                } else {
                    add(m[0], v[1], m[1]);
                    add(v[0], m[0], m[1]);
                    add(v[0], m[1], v[2]);
                }
            }
            sm.first_index = first;
            sm.index_count = static_cast<std::uint32_t>(indices.size()) - first;
        }
        mesh.indices.swap(indices);
        if (middles.empty()) {
            break;
        }
    }
}

} // namespace

std::optional<RenderMesh> dent_mesh(const RenderMesh& mesh, const Mat4& to_vehicle, std::span<const Dent> dents) {
    const auto back = inverse_affine(to_vehicle);
    if (!back || !mesh.skinned_vertices.empty() || mesh.vertices.empty() || mesh.indices.empty()) {
        return std::nullopt;
    }
    RenderMesh out = mesh;
    out.lods.reset();
    out.allow_lod = false; // the levels of the undamaged model would not show the dent
    split_edges(out, to_vehicle, dents);
    const auto moved = [&](Vec3 p) {
        return transform_point(*back, dented_point(dents, transform_point(to_vehicle, p)));
    };
    bool any = false;
    for (Vertex& v : out.vertices) {
        const Vec3 rest = v.position;
        const Vec3 to = moved(rest);
        // The surface near the vertex, bent the same way, gives the new normal: hard and smooth
        // edges stay what they were.
        const Vec3 n = normalize(v.normal);
        if (length(n) > 0) {
            const Vec3 u = normalize(cross(n, std::abs(n.z) < 0.9f ? Vec3{0, 0, 1} : Vec3{1, 0, 0}));
            const Vec3 w = cross(n, u);
            const Vec3 bent = cross(moved(rest + u) - moved(rest - u), moved(rest + w) - moved(rest - w));
            if (length(to - rest) > 1e-3f && length(bent) > 1e-6f) {
                v.normal = normalize(bent);
            }
        }
        if (length(to - rest) > 1e-3f) {
            v.position = to;
            any = true;
        }
    }
    if (!any) {
        return std::nullopt;
    }
    out.bounds = compute_bounds(out.vertices);
    return out;
}

Mat4 dented_wheel(std::span<const Dent> dents, Vec3 hub) {
    Vec3 to = dented_point(dents, hub);
    const Vec3 push{to.x - hub.x, to.y - hub.y, 0};
    const float far = length(push);
    if (!(far > 1e-3f)) {
        return Mat4{};
    }
    const float t = std::clamp((far - kWheelLoose) / (kWheelBroken - kWheelLoose), 0.0f, 1.0f);
    const float broken = t * t * (3 - 2 * t);
    const float lean = (hub.y >= 0 ? kWheelLean : -kWheelLean) * broken;
    // The steering turns both front wheels away from the side of the deepest blow.
    const auto deepest = std::ranges::max_element(dents, {}, &Dent::depth);
    const float turn = (deepest->point.y >= 0 ? -kWheelTurn : kWheelTurn) * broken * (hub.x > 0 ? 1.0f : 0.33f);
    const float sl = std::sin(lean), cl = std::cos(lean), st = std::sin(turn), ct = std::cos(turn);
    Mat3 r; // Rz(turn) * Rx(lean)
    r.m = {{{ct, -st * cl, st * sl}, {st, ct * cl, -ct * sl}, {0, sl, cl}}};
    to.z = hub.z * cl + kWheelHalfWidth * std::abs(sl); // the hub's height is the wheel's radius
    return affine(r, to) * translation(hub * -1.0f);
}

std::optional<std::size_t> broken_wheel(std::span<const Dent> dents, std::span<const Vec3> hubs) {
    std::optional<std::size_t> out;
    float furthest = kWheelOff;
    for (std::size_t i = 0; i < hubs.size(); ++i) {
        Vec3 push = dented_point(dents, hubs[i]) - hubs[i];
        push.z = 0;
        if (const float far = length(push); far > furthest) {
            furthest = far;
            out = i;
        }
    }
    return out;
}

} // namespace oe::render
