#pragma once
// CPU decoding of GPU texture formats, for GPUs without block-compression support,
// for mipmap generation, and for tests.

#include "oe/model/image.hpp"
#include "oe/model/texture.hpp"

namespace oe::render {

// Decodes mip level 0 of an RGBA8 or BC1/2/3 texture to RGBA8. BC1 blocks with
// the 3-colour mode give transparent black for index 3, as Direct3D does. Returns
// an empty image for other formats or if the data is too short.
model::Image decode_texture(const model::Texture& texture);

} // namespace oe::render
