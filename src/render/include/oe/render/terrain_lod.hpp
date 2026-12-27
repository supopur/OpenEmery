#pragma once
// Levels of detail of the ground. Far away most of a map's triangles were ground: 2048 for every
// terrain chunk, however flat and however small on the screen.

#include "oe/render/mesh.hpp"

#include <cstdint>

namespace oe::render {

// How far the ground of a level (1 to kMeshLods) may be from the full one, in world units: about half
// a pixel where the High tier starts to draw that level.
float ground_lod_error(unsigned level);

// Gives a chunk of build_terrain its levels. `cells`: cells along each side, a power of two; else
// nothing happens. The levels have skirts at their edges, which close the gaps to a neighbour of
// another level. For any thread.
void add_terrain_lods(RenderMesh& chunk, std::uint32_t cells);

// The same for what lies on the ground (batches of detail polygons and decals).
void add_ground_lods(RenderMesh& batch);

} // namespace oe::render
