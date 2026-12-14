#pragma once
// Terrain geometry from a heightfield.

#include "oe/model/map.hpp"
#include "oe/render/mesh.hpp"

#include <cstdint>
#include <optional>

namespace oe::render {

// Builds the terrain as one mesh split into `chunks_per_side` x `chunks_per_side`
// square chunks, each its own submesh with its own material, so that every chunk
// can have its own texture. Submesh and material c = row * chunks_per_side + column
// cover chunk (column, row), where column 0 is at -X and row 0 at +Y (the order in
// which the original game stores heights and floor texture chunks, see
// docs/formats/e4m.md). Within a chunk, u runs from 0 at -X to 1 at +X and v from 0
// at +Y to 1 at -Y, so texture row 0 lies at the chunk's +Y edge.
//
// The cell count along each axis (samples - 1) must divide by chunks_per_side;
// otherwise the function returns nullopt.
std::optional<RenderMesh> build_terrain(const model::Heightfield& field, std::uint32_t chunks_per_side);

// Height of the terrain at world (x, y), bilinear between samples; nullopt outside.
std::optional<float> terrain_height(const model::Heightfield& field, float x, float y);

} // namespace oe::render
