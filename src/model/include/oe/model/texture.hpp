#pragma once
// Texture: pixel data in a GPU-ready format, possibly block-compressed.
//
// `Image` (image.hpp) is the decoded RGBA form for things the CPU reads; a Texture
// is what goes to the GPU as it is.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace oe::model {

enum class PixelFormat : std::uint8_t {
    Rgba8, // 4 bytes per pixel, R G B A
    Bc1,   // block compression 1 (DXT1): 8 bytes per 4x4 block
    Bc2,   // block compression 2 (DXT3): 16 bytes per 4x4 block, explicit 4-bit alpha
    Bc3,   // block compression 3 (DXT5): 16 bytes per 4x4 block, interpolated alpha
    Bc5,   // block compression 5: 16 bytes per 4x4 block, two channels (normal maps)
    Bc7,   // block compression 7: 16 bytes per 4x4 block, colour and alpha at high quality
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
    case PixelFormat::Bc5:
    case PixelFormat::Bc7:
        return bw * bh * 16;
    case PixelFormat::Rgba8:
        return std::size_t{width} * height * 4;
    case PixelFormat::R16:
        return std::size_t{width} * height * 2;
    }
    return 0;
}

// Bytes that a texture owns, or that lie in memory someone else keeps (a mapped mod pack): sharing
// them costs no copy. Reads work the same way for both; the first change copies shared bytes.
class PixelData {
public:
    PixelData() = default;
    PixelData(std::vector<std::uint8_t> bytes) : own_(std::move(bytes)) {} // NOLINT: like a vector
    // `owner` keeps `bytes` valid.
    PixelData(std::span<const std::uint8_t> bytes, std::shared_ptr<const void> owner)
        : shared_(bytes), owner_(std::move(owner)) {}

    bool shared() const { return owner_ != nullptr; }
    std::size_t size() const { return owner_ ? shared_.size() : own_.size(); }
    bool empty() const { return size() == 0; }
    const std::uint8_t* data() const { return owner_ ? shared_.data() : own_.data(); }
    const std::uint8_t* begin() const { return data(); }
    const std::uint8_t* end() const { return data() + size(); }
    std::uint8_t operator[](std::size_t i) const { return data()[i]; }

    // The bytes to change, as a vector.
    std::vector<std::uint8_t>& edit() {
        if (owner_) {
            own_.assign(shared_.begin(), shared_.end());
            shared_ = {};
            owner_.reset();
        }
        return own_;
    }

    bool operator==(const PixelData& other) const {
        return size() == other.size() && std::equal(begin(), end(), other.begin());
    }

private:
    std::vector<std::uint8_t> own_;
    std::span<const std::uint8_t> shared_;
    std::shared_ptr<const void> owner_; // null: own_
};

struct Texture {
    PixelFormat format = PixelFormat::Rgba8;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    PixelData data; // all levels, largest first; each level top row first
    // Number of mip levels in `data`; level n is max(1, size >> n) on each axis.
    std::uint32_t mip_levels = 1;

    bool operator==(const Texture&) const = default;
};

} // namespace oe::model
