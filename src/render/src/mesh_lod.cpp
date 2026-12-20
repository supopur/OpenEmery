#include "oe/render/mesh_lod.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace oe::render {

float projected_diameter(Vec3 center, float radius, const Mat4& view, float focal,
                         std::span<const GpuInstance> instances) {
    float largest = 0;
    for (const auto& instance : instances) {
        const auto& r = instance.rows;
        float depth = -view.m[2][3];
        float scale_sq = 0;
        for (int i = 0; i < 3; ++i) {
            depth -= view.m[2][i] *
                     (r[i][0] * center.x + r[i][1] * center.y + r[i][2] * center.z + r[i][3]);
            scale_sq = std::max(scale_sq, r[0][i] * r[0][i] + r[1][i] * r[1][i] + r[2][i] * r[2][i]);
        }
        const float extent = radius * std::sqrt(scale_sq);
        if (!(depth > extent)) {
            return std::numeric_limits<float>::infinity();
        }
        largest = std::max(largest, 2 * extent * focal / (depth - extent));
    }
    return largest;
}

std::vector<Submesh> build_mesh_lod(const RenderMesh& mesh, unsigned cells,
                                    std::vector<std::uint32_t>& extra) {
    if (cells < 2 || cells > 32 || mesh.indices.size() < 288 || !mesh.skinned_vertices.empty()) {
        return {};
    }
    const auto lo = mesh.bounds.min;
    const auto hi = mesh.bounds.max;
    const float width = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
    if (!(width > 0) || !std::isfinite(width)) {
        return {};
    }
    // A vertex cluster picks one existing corner. Keep coincident UV/normal splits
    // intact and never borrow a corner from another material.
    constexpr auto empty = std::numeric_limits<std::uint32_t>::max();
    std::vector<std::uint32_t> grid(cells * cells * cells, empty);
    auto cell = [&](float offset) {
        const float x = offset / width * static_cast<float>(cells);
        return x > 0 ? static_cast<unsigned>(std::min(x, static_cast<float>(cells - 1))) : 0u;
    };
    auto collapse = [&](std::uint32_t i) {
        const auto p = mesh.vertices[i].position;
        auto& rep = grid[(cell(p.z - lo.z) * cells + cell(p.y - lo.y)) * cells + cell(p.x - lo.x)];
        if (rep == empty) {
            rep = i;
        }
        const auto q = mesh.vertices[rep].position;
        return p.x == q.x && p.y == q.y && p.z == q.z ? i : rep;
    };
    const auto start = extra.size();
    auto ranges = mesh.submeshes;
    for (auto& sm : ranges) {
        if (sm.index_count < 96 || sm.index_count % 3 != 0 || sm.material >= mesh.materials.size() ||
            mesh.materials[sm.material].alpha == AlphaMode::Blend ||
            mesh.materials[sm.material].shading != Shading::Surface) {
            continue;
        }
        std::fill(grid.begin(), grid.end(), empty);
        const auto base = extra.size();
        for (unsigned j = 0; j < sm.index_count; j += 3) {
            const auto* tri = mesh.indices.data() + sm.first_index + j;
            const auto a = collapse(tri[0]);
            const auto b = collapse(tri[1]);
            const auto c = collapse(tri[2]);
            if (a != b && b != c && c != a) {
                extra.insert(extra.end(), {a, b, c});
            }
        }
        const auto count = extra.size() - base;
        if (count < 3 || count > sm.index_count * 3ull / 4) {
            extra.resize(base);
        } else {
            sm.first_index = static_cast<std::uint32_t>(mesh.indices.size() + base);
            sm.index_count = static_cast<std::uint32_t>(count);
        }
    }
    return extra.size() == start ? std::vector<Submesh>{} : ranges;
}

} // namespace oe::render
