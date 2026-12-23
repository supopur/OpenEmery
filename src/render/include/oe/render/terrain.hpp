#pragma once
// Terrain geometry from a heightfield.

#include "oe/model/map.hpp"
#include "oe/render/mesh.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace oe::render {

// Builds the terrain as `chunks_per_side` x `chunks_per_side` square chunks, each
// its own mesh with one material, so that every chunk can have its own texture
// and be culled on its own. Chunk c = row * chunks_per_side + column covers
// (column, row), where column 0 is at -X and row 0 at +Y (the order in
// which the original game stores heights and floor texture chunks, see
// docs/formats/e4m.md). Within a chunk, u runs from 0 at -X to 1 at +X and v from 0
// at +Y to 1 at -Y, so texture row 0 lies at the chunk's +Y edge.
//
// The cell count along each axis (samples - 1) must divide by chunks_per_side;
// otherwise the function returns nullopt. An optional byte per chunk selects
// which meshes to rebuild. Unselected entries stay empty.
std::optional<std::vector<RenderMesh>> build_terrain(const model::Heightfield& field,
                                                     std::uint32_t chunks_per_side,
                                                     std::span<const std::uint8_t> dirty = {});

// Height of the terrain at world (x, y), bilinear between samples; nullopt outside.
std::optional<float> terrain_height(const model::Heightfield& field, float x, float y);

} // namespace oe::render
