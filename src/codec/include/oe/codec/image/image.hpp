#pragma once
// Common image files: PNG, JPEG, TGA and BMP (read), PNG (write).
//
// Mods ship model textures in all of these. Decoding uses stb_image.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/image.hpp"

namespace oe::codec::image {

// Decodes PNG, JPEG, TGA, BMP (and the other formats stb_image knows) to RGBA8.
Result<model::Image> read_image(ByteView data);

// Encodes an RGBA8 image as PNG.
Result<Bytes> write_png(const model::Image& image);

} // namespace oe::codec::image
