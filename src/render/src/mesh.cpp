#include "oe/render/mesh.hpp"

#include <algorithm>

namespace oe::render {

RenderMesh build_render_mesh(const model::Mesh& mesh) {
    RenderMesh out;
    out.vertices.resize(mesh.vertices.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        const auto& v = mesh.vertices[i];
        Vertex& o = out.vertices[i];
        o.position = v.position;
        o.normal = v.normal;
        o.uv = v.uv;
        if (i < mesh.vertex_colors.size()) {
            const std::uint32_t argb = mesh.vertex_colors[i];
            o.color = (argb & 0xff00ff00u) | (argb >> 16 & 0xffu) | (argb & 0xffu) << 16; // swap R and B
        }
    }
    const std::size_t nmat = std::max<std::size_t>(1, mesh.materials.size());
    out.materials.resize(nmat);

    std::vector<std::vector<std::uint32_t>> by_material(nmat);
    const auto nv = static_cast<std::uint32_t>(mesh.vertices.size());
    for (const auto& t : mesh.triangles) {
        if (t.material >= nmat || t.vertices[0] >= nv || t.vertices[1] >= nv || t.vertices[2] >= nv) {
            continue;
        }
        auto& list = by_material[t.material];
        list.insert(list.end(), t.vertices.begin(), t.vertices.end());
    }
    for (std::uint32_t m = 0; m < nmat; ++m) {
        if (by_material[m].empty()) {
            continue;
        }
        out.submeshes.push_back({static_cast<std::uint32_t>(out.indices.size()),
                                 static_cast<std::uint32_t>(by_material[m].size()), m});
        out.indices.insert(out.indices.end(), by_material[m].begin(), by_material[m].end());
    }
    out.bounds = compute_bounds(out.vertices);
    return out;
}

Aabb compute_bounds(const std::vector<Vertex>& vertices) {
    if (vertices.empty()) {
        return {};
    }
    Aabb b{vertices[0].position, vertices[0].position};
    for (const auto& v : vertices) {
        b.min = {std::min(b.min.x, v.position.x), std::min(b.min.y, v.position.y),
                 std::min(b.min.z, v.position.z)};
        b.max = {std::max(b.max.x, v.position.x), std::max(b.max.y, v.position.y),
                 std::max(b.max.z, v.position.z)};
    }
    return b;
}

} // namespace oe::render
