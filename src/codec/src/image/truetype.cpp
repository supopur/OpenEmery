#include "oe/codec/image/truetype.hpp"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <stb_truetype.h>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace oe::codec::image {

namespace {

// stb_truetype trusts its input: this is for fonts of the operating system, not for mod files.
bool open(std::span<const std::uint8_t> ttf, stbtt_fontinfo& info) {
    if (ttf.size() < 12) {
        return false;
    }
    const int offset = stbtt_GetFontOffsetForIndex(ttf.data(), 0);
    return offset >= 0 && stbtt_InitFont(&info, ttf.data(), offset) != 0;
}

// Pixels per font unit for capitals this tall; 0 if the face has no "H".
float scale_for_caps(const stbtt_fontinfo& info, float cap_height) {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (stbtt_GetCodepointBox(&info, 'H', &x0, &y0, &x1, &y1) == 0 || y1 <= 0) {
        return 0;
    }
    return cap_height / static_cast<float>(y1);
}

constexpr std::pair<char32_t, char32_t> kRanges[] = {
    {0x20, 0x7e},     {0xa0, 0x24f},    {0x370, 0x3ff},   {0x400, 0x45f},
    {0x2010, 0x2027}, {0x20ac, 0x20ac}, {0x2122, 0x2122},
};

} // namespace

float truetype_advance(std::span<const std::uint8_t> ttf, float cap_height, char32_t code_point) {
    stbtt_fontinfo info;
    if (!open(ttf, info) || stbtt_FindGlyphIndex(&info, static_cast<int>(code_point)) == 0) {
        return 0;
    }
    int advance = 0, bearing = 0;
    stbtt_GetCodepointHMetrics(&info, static_cast<int>(code_point), &advance, &bearing);
    return static_cast<float>(advance) * scale_for_caps(info, cap_height);
}

Result<model::BitmapFont> read_truetype(std::span<const std::uint8_t> ttf, const TrueTypeCells& cells) {
    stbtt_fontinfo info;
    if (!open(ttf, info)) {
        return make_error("not a TrueType font");
    }
    const std::uint32_t line_height = cells.height;
    const float scale = scale_for_caps(info, cells.cap_height);
    if (line_height < 4 || line_height > 256 || !(scale > 0) || !(cells.cap_height <= 256)) {
        return make_error("font size out of range");
    }
    const int baseline = static_cast<int>(std::lround(cells.baseline));
    const int inset = static_cast<int>(std::lround(cells.padding * 0.5f));

    // Glyph cells in rows, a transparent pixel between them.
    constexpr std::uint32_t kWidth = 1024;
    model::BitmapFont font;
    std::uint32_t x = 1, y = 1;
    for (const auto& [first, last] : kRanges) {
        for (char32_t c = first; c <= last; ++c) {
            const int index = stbtt_FindGlyphIndex(&info, static_cast<int>(c));
            if (index == 0) {
                continue;
            }
            int advance = 0, bearing = 0;
            stbtt_GetGlyphHMetrics(&info, index, &advance, &bearing);
            const auto width = static_cast<std::uint32_t>(
                std::clamp(std::lround(static_cast<float>(advance) * scale + cells.padding), 0L,
                           static_cast<long>(kWidth - 2)));
            if (x + width + 1 > kWidth) {
                x = 1;
                y += line_height + 1;
            }
            font.glyphs.push_back({c, x, y, width, line_height, 0});
            x += width + 1;
        }
    }
    model::Image atlas;
    atlas.width = kWidth;
    atlas.height = y + line_height + 1;
    atlas.rgba.assign(std::size_t{atlas.width} * atlas.height * 4, 255);
    for (std::size_t i = 3; i < atlas.rgba.size(); i += 4) {
        atlas.rgba[i] = 0;
    }
    std::vector<std::uint8_t> bitmap;
    for (const model::Glyph& g : font.glyphs) {
        int w = 0, h = 0, left = 0, top = 0;
        std::uint8_t* pixels = stbtt_GetCodepointBitmap(&info, scale, scale, static_cast<int>(g.codepoint), &w, &h, &left, &top);
        if (!pixels) {
            continue; // a space
        }
        // The ink sits at its bearing on the baseline; what leaves the cell is cut.
        for (int row = 0; row < h; ++row) {
            const int cy = baseline + top + row;
            for (int col = 0; col < w; ++col) {
                const int cx = inset + left + col;
                if (cx < 0 || cy < 0 || cx >= static_cast<int>(g.width) || cy >= static_cast<int>(g.height)) {
                    continue;
                }
                const std::size_t at = (std::size_t{g.y + static_cast<std::uint32_t>(cy)} * atlas.width + g.x +
                                        static_cast<std::uint32_t>(cx)) * 4 + 3;
                atlas.rgba[at] = pixels[row * w + col];
            }
        }
        stbtt_FreeBitmap(pixels, nullptr);
    }
    font.atlas = std::move(atlas);
    font.cell_padding = cells.padding;
    return font;
}

} // namespace oe::codec::image
