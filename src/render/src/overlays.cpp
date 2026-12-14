#include "oe/render/overlays.hpp"

#include <cmath>

namespace oe::render {

void OverlayBatcher::add(const model::Mesh& mesh, Vec3 offset, std::uint32_t texture, std::uint8_t layer,
                         float uv_scale) {
    const auto nv = static_cast<std::uint32_t>(mesh.vertices.size());
    bool any = false;
    for (const auto& t : mesh.triangles) {
        if (t.vertices[0] >= nv || t.vertices[1] >= nv || t.vertices[2] >= nv) {
            continue;
        }
        Vec3 p[3];
        bool finite = true;
        for (int k = 0; k < 3; ++k) {
            const Vec3& v = mesh.vertices[t.vertices[k]].position;
            p[k] = {v.x + offset.x, v.y + offset.y, v.z + offset.z};
            finite = finite && std::isfinite(p[k].x) && std::isfinite(p[k].y) && std::isfinite(p[k].z);
        }
        if (!finite) {
            continue;
        }
        // The cell of the triangle's centre: a triangle lives in exactly one batch.
        const float cx = (p[0].x + p[1].x + p[2].x) / 3, cy = (p[0].y + p[1].y + p[2].y) / 3;
        const Key key{layer, texture, static_cast<std::int32_t>(std::floor(cx / cell_size_)),
                      static_cast<std::int32_t>(std::floor(cy / cell_size_))};
        RenderMesh& batch = batches_[key];
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t i = t.vertices[k];
            const auto& src = mesh.vertices[i];
            Vertex v;
            v.position = p[k];
            v.normal = src.normal;
            if (!std::isfinite(v.normal.x) || !std::isfinite(v.normal.y) || !std::isfinite(v.normal.z) ||
                (v.normal.x == 0 && v.normal.y == 0 && v.normal.z == 0)) {
                v.normal = {0, 0, 1};
            }
            v.uv = {src.uv.x * uv_scale, src.uv.y * uv_scale};
            if (i < mesh.vertex_colors.size()) {
                const std::uint32_t argb = mesh.vertex_colors[i];
                v.color = (argb & 0xff00ff00u) | (argb >> 16 & 0xffu) | (argb & 0xffu) << 16; // swap R and B
            }
            batch.indices.push_back(static_cast<std::uint32_t>(batch.vertices.size()));
            batch.vertices.push_back(v);
        }
        ++triangles_;
        any = true;
    }
    pieces_ += any ? 1 : 0;
}

std::vector<RenderMesh> OverlayBatcher::build() const {
    std::vector<RenderMesh> out;
    out.reserve(batches_.size());
    for (const auto& [key, batch] : batches_) {
        RenderMesh m = batch;
        m.materials.resize(1);
        m.materials[0].texture = std::get<1>(key);
        m.materials[0].alpha = AlphaMode::Blend;
        m.materials[0].layer = std::get<0>(key);
        m.submeshes = {{0, static_cast<std::uint32_t>(m.indices.size()), 0}};
        m.bounds = compute_bounds(m.vertices);
        out.push_back(std::move(m));
    }
    return out;
}

} // namespace oe::render
