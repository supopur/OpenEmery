#pragma once
// Terrain floor tiles with a border taken from the neighbouring chunks, so that filtering at a
// chunk's edge blends with the tile next to it and no line shows (docs/formats/e4m.md "Borders
// between tiles"). CPU only; the result goes to the GPU as it is.

#include "oe/core/result.hpp"
#include "oe/model/texture.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace oe::render {

// Width of the border in texels: one BC1 block.
inline constexpr std::uint32_t kFloorBorder = 4;
// FloorTileSet::chunk_tile of a chunk without a tile.
inline constexpr std::uint32_t kNoFloorTile = 0xffffffffu;

struct FloorTileSet {
    // BC1 with its whole mip chain, each side the source side plus 2 * kFloorBorder.
    std::vector<model::Texture> tiles;
    std::vector<std::uint32_t> chunk_tile; // per chunk, index into `tiles`, or kNoFloorTile
    // Bordered uv = uv * uv_scale + uv_offset, the same for u and v: 0 and 1 of the chunk fall on
    // the inner edges of the border.
    float uv_scale = 1;
    float uv_offset = 0;
};

// `tiles` are square BC1 textures of one size, a multiple of 4 (only level 0 is read).
// `chunk_tiles` holds chunks_x * chunks_y indices into them; a negative or too large one means
// the chunk has no tile. Chunk i = row * chunks_x + column, row 0 at +Y and column 0 at -X;
// tile pixel row 0 lies along the chunk's +Y edge and pixel columns run to +X, so the next row's
// chunk continues the picture downwards.
//
// Where there is no neighbour (the map's edge, a chunk without a tile) the tile's own edge texels
// are repeated. Level 0 copies the source blocks without loss. Chunks whose result would be the
// same share one output tile. Works on up to `threads` threads (0: one per processor). Fails on
// any other format, mixed sizes, short data or a wrong number of chunk entries.
Result<FloorTileSet> build_floor_tiles(std::span<const model::Texture> tiles,
                                       std::span<const std::int32_t> chunk_tiles, std::uint32_t chunks_x,
                                       std::uint32_t chunks_y, unsigned threads);

} // namespace oe::render
