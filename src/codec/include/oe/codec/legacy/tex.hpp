#pragma once
// Vision raw textures (.tex). See docs/formats/tex.md.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/texture.hpp"

#include <cstdint>

namespace oe::codec::legacy {

struct TexInfo {
    // Header word at offset 4: 1 on PlainWhite and perlinnoise, 0 on the two
    // "_nos3tc" files. Meaning unknown (likely: may be compressed on upload).
    std::uint16_t flags = 0;
};

// 24-bit files become Rgba8 (opaque), 16-bit files R16. Fails on header values
// that differ from every known file.
Result<model::Texture> read_tex(ByteView data, TexInfo* info = nullptr);

} // namespace oe::codec::legacy
