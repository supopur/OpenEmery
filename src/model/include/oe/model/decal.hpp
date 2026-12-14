#pragma once
// DecalMesh: precomputed vertices of decals projected onto an object's surface
// (e.g. soot marks that appear when the object burns).
//
// The vertices form one or more square grids, stored one after another. The grid
// sizes are not part of this type: they come from the decal definitions of the
// owning object, in the same order, and the vertex count is the sum of their
// sizes. Within a grid, vertices are most likely stored row by row, with u
// growing along a row and v from row to row; triangulation is not yet known.
//
// Values are kept as stored: positions are in the owning object's local space,
// in the same units as its mesh.

#include "oe/core/math.hpp"

#include <vector>

namespace oe::model {

struct DecalVertex {
    Vec3 position;
    // Unit surface normal, or (0, 0, 0) if the projection found no surface. Such a
    // vertex is a hole in the grid: its position and uv carry no meaning (uv may even
    // hold arbitrary float bit patterns, which are preserved as they are).
    Vec3 normal;
    Vec2 uv;

    bool operator==(const DecalVertex&) const = default;

    bool has_surface() const noexcept { return normal.x != 0 || normal.y != 0 || normal.z != 0; }
};

struct DecalMesh {
    std::vector<DecalVertex> vertices;

    bool operator==(const DecalMesh&) const = default;
};

} // namespace oe::model
