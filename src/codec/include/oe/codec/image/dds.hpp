#pragma once
// DirectDraw Surface textures (.dds). See docs/formats/dds.md.
//
// DDS is not an Emergency 4 format but a common one; the original game and mods
// store most textures in it. Block-compressed data (DXT1/3/5) stays compressed so
// it can go to the GPU as it is; uncompressed layouts are converted to RGBA8.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/image.hpp"
#include "oe/model/texture.hpp"

#include <memory>

namespace oe::codec::image {

// True if the data starts with the DDS magic.
bool is_dds(ByteView data) noexcept;

// Reads a 2D texture with all its mip levels. Cube maps and volume textures read
// their first face/slice only. Fails on pixel formats other than DXT1, DXT3, DXT5, BC5, BC7
// and uncompressed RGB(A) with 8-bit-aligned or 4-bit masks of 16, 24 or 32 bits.
// A file whose mip chain is cut short keeps the complete levels.
// With an `owner`, which keeps `data` valid, block-compressed levels are not copied.
Result<model::Texture> read_dds(ByteView data, std::shared_ptr<const void> owner = {});

// A DDS file of a BC1 (DXT1), BC3 (DXT5), BC5 or BC7 texture, with its mip levels as they are. BC5 and
// BC7 take the DX10 header.
Result<Bytes> write_dds_bc(const model::Texture& texture);

// The pixels of one mip level of an Rgba8 or block-compressed texture: the smallest level that is
// still at least `min_size` on its longer side (the largest, if none is). For what the CPU has to
// see, such as thumbnails.
Result<model::Image> decode_level(const model::Texture& texture, std::uint32_t min_size);

} // namespace oe::codec::image
