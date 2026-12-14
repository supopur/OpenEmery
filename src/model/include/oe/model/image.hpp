#pragma once
// A decoded image in memory: 8-bit RGBA, rows top to bottom, no padding.
// Codecs convert other pixel layouts to this. Compressed GPU formats (DXT/BC)
// are not decoded into Image; they stay in their own model types.

#include <cstdint>
#include <vector>

namespace oe::model {

struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba; // width * height * 4 bytes

    bool operator==(const Image&) const = default;

    bool valid() const noexcept { return rgba.size() == std::size_t{width} * height * 4; }
};

} // namespace oe::model
