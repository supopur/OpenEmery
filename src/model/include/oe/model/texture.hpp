#pragma once
// Texture: pixel data in a GPU-ready format, possibly block-compressed.
//
// `Image` (image.hpp) is the decoded RGBA form for things the CPU reads; a Texture
// is what goes to the GPU as it is.

#include <cstdint>
#include <vector>

namespace oe::model {

enum class PixelFormat : std::uint8_t {
    Rgba8, // 4 bytes per pixel, R G B A
    Bc1,   // block compression 1 (DXT1): 8 bytes per 4x4 block
    R16,   // one unsigned 16-bit channel per pixel, little-endian (height data)
};

struct Texture {
    PixelFormat format = PixelFormat::Rgba8;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> data; // top row first; one mip level

    bool operator==(const Texture&) const = default;
};

} // namespace oe::model
