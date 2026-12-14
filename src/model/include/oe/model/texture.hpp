#pragma once
// Texture: pixel data in a GPU-ready format, possibly block-compressed.
//
// `Image` (image.hpp) is the decoded RGBA form for things the CPU reads; a Texture
// is what goes to the GPU as it is.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace oe::model {

enum class PixelFormat : std::uint8_t {
    Rgba8, // 4 bytes per pixel, R G B A
    Bc1,   // block compression 1 (DXT1): 8 bytes per 4x4 block
    Bc2,   // block compression 2 (DXT3): 16 bytes per 4x4 block, explicit 4-bit alpha
    Bc3,   // block compression 3 (DXT5): 16 bytes per 4x4 block, interpolated alpha
    R16,   // one unsigned 16-bit channel per pixel, little-endian (height data)
};

// Bytes of one mip level of the given size.
inline std::size_t texture_level_size(PixelFormat format, std::uint32_t width, std::uint32_t height) {
    const std::size_t bw = (std::size_t{width} + 3) / 4;
    const std::size_t bh = (std::size_t{height} + 3) / 4;
    switch (format) {
    case PixelFormat::Bc1:
        return bw * bh * 8;
    case PixelFormat::Bc2:
    case PixelFormat::Bc3:
        return bw * bh * 16;
    case PixelFormat::Rgba8:
        return std::size_t{width} * height * 4;
    case PixelFormat::R16:
        return std::size_t{width} * height * 2;
    }
    return 0;
}

struct Texture {
    PixelFormat format = PixelFormat::Rgba8;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> data; // all levels, largest first; each level top row first
    // Number of mip levels in `data`; level n is max(1, size >> n) on each axis.
    std::uint32_t mip_levels = 1;

    bool operator==(const Texture&) const = default;
};

} // namespace oe::model
