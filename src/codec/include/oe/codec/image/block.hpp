#pragma once
// BC5 and BC7, the formats of material maps (docs/presentation.md "Material maps", D-198). Encoding by
// bc7enc_rdo, decoding by bcdec; both keep no state after their start, so threads may share them.

#include "oe/core/result.hpp"
#include "oe/model/texture.hpp"

#include <cstdint>

namespace oe::codec::image {

// Every level of an RGBA8 mip chain as BC5 (red and green only) or BC7, on all cores. `colour`: errors
// are weighed as the eye sees them; false for data, where every channel counts the same.
Result<model::Texture> encode_blocks(const model::Texture& rgba, model::PixelFormat format, bool colour);

// One level of BC5 or BC7 blocks to RGBA8, row by row. BC5 gives blue 0 and alpha 255. `blocks` holds
// the whole level (model::texture_level_size) and `rgba` width x height x 4 bytes.
void decode_blocks(model::PixelFormat format, const std::uint8_t* blocks, std::uint32_t width,
                   std::uint32_t height, std::uint8_t* rgba);

} // namespace oe::codec::image
