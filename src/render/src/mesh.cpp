#include "oe/render/mesh.hpp"

#include <algorithm>

namespace oe::render {

RenderMesh build_render_mesh(const model::Mesh& mesh) {
    RenderMesh out;
    out.allow_lod = true;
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

std::vector<SkinnedVertex> build_skinned_vertices(const model::Mesh& mesh, std::size_t* truncated) {
    std::vector<SkinnedVertex> out;
    if (mesh.skin.empty() || mesh.bones.empty() || mesh.bones.size() > kMaxSkinBones) {
        return out;
    }
    const RenderMesh plain = build_render_mesh(mesh); // for uv and color conversion
    out.resize(mesh.vertices.size());
    std::size_t cut = 0;
    std::vector<const model::SkinInfluence*> sorted;
    for (std::size_t i = 0; i < out.size(); ++i) {
        SkinnedVertex& o = out[i];
        o.uv = plain.vertices[i].uv;
        o.color = plain.vertices[i].color;
        sorted.clear();
        if (i < mesh.skin.size()) {
            for (const auto& inf : mesh.skin[i]) {
                if (inf.bone < mesh.bones.size() && inf.weight > 0) {
                    sorted.push_back(&inf);
                }
            }
        }
        std::stable_sort(sorted.begin(), sorted.end(),
                         [](const auto* a, const auto* b) { return a->weight > b->weight; });
        if (sorted.size() > kMaxSkinInfluences) {
            sorted.resize(kMaxSkinInfluences);
            ++cut;
        }
        float total = 0;
        for (const auto* inf : sorted) {
            total += inf->weight;
        }
        if (sorted.empty() || total <= 0) {
            o.influence[0] = {mesh.vertices[i].position.x, mesh.vertices[i].position.y,
                              mesh.vertices[i].position.z, 0};
            o.normal[0] = mesh.vertices[i].normal;
            continue;
        }
        for (std::size_t k = 0; k < sorted.size(); ++k) {
            const auto& inf = *sorted[k];
            o.influence[k] = {inf.local_position.x, inf.local_position.y, inf.local_position.z,
                              inf.weight / total};
            o.normal[k] = inf.local_normal;
            o.bones[k] = static_cast<std::uint8_t>(inf.bone);
        }
    }
    if (truncated) {
        *truncated = cut;
    }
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
