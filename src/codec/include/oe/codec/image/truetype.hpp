#pragma once
// TrueType fonts -> the model's bitmap font (through stb_truetype).

#include "oe/core/result.hpp"
#include "oe/model/font.hpp"

#include <cstdint>
#include <span>

namespace oe::codec::image {

// How glyphs sit in their cells, in pixels. The size of the face is given by how tall its
// capitals are, which can be measured in any other rendering of a font.
struct TrueTypeCells {
    std::uint32_t height = 16; // of every cell (the line)
    float baseline = 12;       // below the cell's top
    float cap_height = 9;      // the height of "H"
    float padding = 0;         // cell width beyond the advance; the glyph is centred in it
};

// Advance width of one code point, in pixels, for capitals `cap_height` tall; 0 if the face
// has no such glyph.
float truetype_advance(std::span<const std::uint8_t> ttf, float cap_height, char32_t code_point);

// Latin (with all European accents), Greek, Cyrillic and common punctuation in an embedded
// atlas, white with the coverage in alpha.
Result<model::BitmapFont> read_truetype(std::span<const std::uint8_t> ttf, const TrueTypeCells& cells);

} // namespace oe::codec::image
