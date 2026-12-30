#pragma once
// Common image files: PNG, JPEG, TGA and BMP (read), PNG and JPEG (write).
//
// Mods ship model textures in all of these. Decoding uses stb_image, common PNGs zlib (png.cpp).

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/image.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace oe::codec::image {

// Decodes PNG, JPEG, TGA, BMP (and the other formats stb_image knows) to RGBA8.
Result<model::Image> read_image(ByteView data);

// The fast path read_image() takes first: PNGs of 8 bits a channel that are not interlaced,
// byte for byte as stb_image gives them. Empty: not such a file, or a damaged one.
std::optional<model::Image> read_png_fast(ByteView data);

// Decodes a Radiance .hdr picture, or any other as light (sRGB undone).
Result<model::FloatImage> read_float_image(ByteView data);

// The size read_image() would give, from the header alone: check it before decoding a mod's file.
struct ImageSize {
    std::uint32_t width = 0, height = 0;
};
Result<ImageSize> image_size(ByteView data);

// Encodes an RGBA8 image as PNG.
Result<Bytes> write_png(const model::Image& image);
// The same as JPEG, without its transparency. `quality`: 1 to 100.
Result<Bytes> write_jpeg(const model::Image& image, int quality = 88);
// Smaller by averaging, to fit into width x height with the same proportions. One that fits stays as it is.
model::Image shrink(model::Image image, std::uint32_t width, std::uint32_t height);

// A grayscale PNG of 8 or 16 bits: heights and other data a map keeps as pictures. Written
// uncompressed, so that the same samples give the same bytes on every system.
struct GrayImage {
    std::uint32_t width = 0, height = 0;
    int bits = 8;                       // 8 or 16
    std::vector<std::uint16_t> samples; // row by row; below 256 when 8 bits
};
Result<Bytes> write_gray_png(const GrayImage& image);
// Any PNG, as gray of the depth asked for (8 or 16).
Result<GrayImage> read_gray_png(ByteView data, int bits);

} // namespace oe::codec::image
