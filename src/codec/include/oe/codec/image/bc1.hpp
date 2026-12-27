#pragma once
// BC1 (DXT1) and BC3 (DXT5) encoding, with the mip chain. Not an Emergency 4 format: the encoder behind the floor
// import (`oe-tool floor-import`, D-127) and any tool that wants block-compressed textures with
// their own mip levels, so that the GPU gets them as they are.
//
// The encoder is stb_dxt (public domain, the stb release we already pin). It keeps no state, so
// several threads may encode at once.

#include "oe/core/result.hpp"
#include "oe/model/image.hpp"
#include "oe/model/texture.hpp"

#include <cstdint>
#include <vector>

namespace oe::codec::image {

// How a mip level is made from the one above it (each pixel the mean of 2 x 2).
enum class MipFilter : std::uint8_t {
    // Colours are turned to linear light, averaged and turned back. What the GPU would compute
    // for an sRGB texture, so a far view is as bright as a near one. The default.
    LinearLight,
    // The 8-bit values are averaged as they are: darker where a bright and a dark pixel meet.
    Srgb,
};

struct Bc1Options {
    bool mips = true; // the whole chain down to 1 x 1, else level 0 only
    MipFilter filter = MipFilter::LinearLight;
    bool high_quality = true; // two refinement steps a block instead of one (about a third slower)
};

// A BC1 texture of the image's colours; its alpha is ignored. Sizes that are not a multiple of 4
// are padded by repeating the edge. A level of an odd side takes the nearest pixel past the edge
// twice (the floor's tiles are powers of two, where this never happens).
Result<model::Texture> encode_bc1(const model::Image& image, const Bc1Options& options = {});

// Every level of an RGBA8 mip chain (level 0 first, tightly packed, the chain may be incomplete) as
// BC1 (alpha ignored) or BC3 (DXT5: alpha blocks and colour blocks), level for level. The levels are
// taken as they are, so a chain made by render::with_mips gives exactly its mips, and an authored
// one is kept.
Result<model::Texture> encode_bc_levels(const model::Texture& rgba, model::PixelFormat format,
                                        bool high_quality = true);

// Only the levels below level 0 of the chain encode_bc1 would make (levels 1 to 1 x 1, one after
// another; empty for a 1 x 1 image), for a caller that already has level 0 as blocks.
// `options.mips` is ignored.
Result<std::vector<std::uint8_t>> encode_bc1_lower_levels(const model::Image& image,
                                                          const Bc1Options& options = {});

} // namespace oe::codec::image
