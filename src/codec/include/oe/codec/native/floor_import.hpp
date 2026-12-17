#pragma once
// Cuts one big ground picture into a native floor folder (`oe-tool floor-import`, D-127): 16 x 16
// tiles, one for each terrain chunk, each BC1 with its own mip chain, so that the GPU gets them as
// they are. The legacy `.eft` is fixed at 512-pixel tiles; this is how a map gets a sharper floor
// without a legacy file for it.

#include "oe/codec/image/bc1.hpp"
#include "oe/codec/native/map.hpp"

#include <functional>
#include <string>

namespace oe::codec::native {

// Tiles on a side: the terrain has 16 x 16 chunks and each shows one tile.
inline constexpr std::uint32_t kFloorGrid = 16;

struct FloorImportOptions {
    image::Bc1Options encode;
    unsigned threads = 0; // 0: one for each core
};

// Where one finished file goes: `floor.toml`, then `tile_000.dds` ... `tile_255.dds`, by name. It is
// called from several threads at once, for different names; a failure stops the import.
using FloorSink = std::function<Result<void>(const std::string& name, Bytes data)>;

// `picture` is square, north up (row 0 along the +Y edge), its side a multiple of 16 (a tile is 4 to 4096 pixels).
// The tile of chunk (column, row) is the block of the picture at that column and row, so tile k is
// the tile k of a legacy floor of the same map and the chunk table is 0, 1, 2, ... 255. Tile
// pictures are encoded one at a time on each thread, and every file goes to `sink` as soon as it is
// made: nothing but the picture itself and the tiles being worked on is in memory.
Result<void> import_floor(const model::Image& picture, const FloorImportOptions& options, const FloorSink& sink);

} // namespace oe::codec::native
