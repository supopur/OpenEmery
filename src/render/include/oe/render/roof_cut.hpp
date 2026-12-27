#pragma once
// A car's roof cut off (docs/presentation.md "Removed parts and crews"): a rigid mesh split by a
// horizontal plane of the vehicle, and what makes the two halves read as an open car. Pure
// functions of the meshes.

#include "oe/core/math.hpp"
#include "oe/render/mesh.hpp"

#include <optional>

namespace oe::render {

struct RoofCut {
    std::optional<RenderMesh> below, above; // none: nothing of the mesh is on that side
};

// Splits `mesh`, placed in the vehicle by `to_vehicle`, at z = `height` of the vehicle. Triangles
// across the plane are cut exactly; the halves stay in the mesh's own space, with its materials.
// Nothing for skinned and empty meshes.
RoofCut cut_roof(const RenderMesh& mesh, const Mat4& to_vehicle, float height);

// Adds a dark inner side to the cut off roof: its opaque triangles again, moved inward.
void add_roof_lining(RenderMesh& above);

// Adds a floor, inner walls and seats to the body below the cut. `body`: the vehicle's box, `cabin`:
// the box of what was cut off, both in vehicle space; `cut`: the plane's height. Nothing is added if
// `to_vehicle` cannot be inverted or the body has no outline.
void add_car_interior(RenderMesh& below, const Mat4& to_vehicle, const Aabb& body, const Aabb& cabin, float cut);

} // namespace oe::render
