#pragma once
// Dents in rigid models (docs/presentation.md "Dents"): the metal round a blow is pushed in and
// crumpled. Large triangles there are split first, so that a low-poly door can bend at all.
// Everything is a pure function of the position in the vehicle, so separate parts (body, door)
// and split vertices along a seam stay together, and every client gets the same dent.

#include "oe/core/math.hpp"
#include "oe/model/dents.hpp"
#include "oe/render/mesh.hpp"

#include <cstddef>
#include <optional>
#include <span>

namespace oe::render {

// The blows and where they move a point: shared with the simulation (model/dents.hpp).
using Dent = model::Dent;
using model::dented_point;

// A copy of `mesh` with the dents; `to_vehicle` places the mesh in the vehicle. Nothing if no dent
// reaches it, for skinned meshes and for a placement that cannot be inverted.
std::optional<RenderMesh> dent_mesh(const RenderMesh& mesh, const Mat4& to_vehicle, std::span<const Dent> dents);

// What the dents do to a wheel with its hub at `hub`, in the vehicle: it moves with the metal, and
// the harder that is pushed there, the more its suspension gives way: the top leans in and the
// wheel turns, both front wheels the same way. It stays on the ground. Identity if none reaches it.
Mat4 dented_wheel(std::span<const Dent> dents, Vec3 hub);

// Which wheel, by its hub, the dents tear off: the one pushed furthest, if that is far enough.
std::optional<std::size_t> broken_wheel(std::span<const Dent> dents, std::span<const Vec3> hubs);

} // namespace oe::render
