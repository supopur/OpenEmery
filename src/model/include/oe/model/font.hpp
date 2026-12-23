#pragma once
// A bitmap font: glyph rectangles in one atlas image.
//
// The atlas is either embedded (`atlas` holds the decoded pixels) or external:
// then `atlas` is empty and the pixels live in a separate texture. A reader that
// only sees the font's bytes cannot know where that texture is; the loader that
// knows the font's location names it in `atlas_reference`.
//
// In an embedded atlas, alpha is the glyph coverage and the background is
// transparent, whatever the source stored, so a renderer can draw and tint
// glyphs without knowing where the font came from.

#include "oe/model/image.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace oe::model {

struct Glyph {
    char32_t codepoint = 0;
    // Rectangle in the atlas, in pixels, origin at the top left.
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    // Where the top of the rectangle sits below the top of the line, in pixels.
    // 0 for fonts whose glyphs are full line-height cells.
    std::int32_t y_offset = 0;

    bool operator==(const Glyph&) const = default;
};

struct BitmapFont {
    // In source order. A code point may appear more than once (sources use
    // U+0000 as a filler entry); lookups take the first.
    std::vector<Glyph> glyphs;
    std::optional<Image> atlas;
    // When `atlas` is empty: path (UTF-8) of the texture holding the glyph pixels.
    std::string atlas_reference;
    // Extra width per glyph cell beyond the natural advance, in atlas pixels (if known).
    std::optional<float> cell_padding;

    bool operator==(const BitmapFont&) const = default;

    // First glyph for a code point, or nullptr.
    const Glyph* find(char32_t codepoint) const noexcept {
        auto it = std::find_if(glyphs.begin(), glyphs.end(),
                               [codepoint](const Glyph& g) { return g.codepoint == codepoint; });
        return it == glyphs.end() ? nullptr : &*it;
    }
};

} // namespace oe::model
