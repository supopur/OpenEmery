#pragma once

#include "oe/render/instances.hpp"
#include "oe/render/mesh.hpp"

#include <span>

namespace oe::render {

// Largest projected diameters (pixels) for the coarse and medium index lists.
struct MeshLodThresholds {
    float coarse_px = 24, medium_px = 48;
    bool operator==(const MeshLodThresholds&) const = default;
};

// For a validated, rigid triangle list. Returned ranges index the original indices
// followed by the contents of extra. Empty means no worthwhile reduction.
std::vector<Submesh> build_mesh_lod(const RenderMesh& mesh, unsigned cells,
                                    std::vector<std::uint32_t>& extra);

// Largest projected diameter in an instanced draw. Keep the whole batch together.
float projected_diameter(Vec3 center, float radius, const Mat4& view, float focal,
                         std::span<const GpuInstance> instances);

} // namespace oe::render
