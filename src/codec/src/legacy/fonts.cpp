#include "oe/codec/legacy/fonts.hpp"

#include "oe/core/text.hpp"

#include <algorithm>
#include <array>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::legacy {
namespace {

// Largest atlas side we build or accept. Bounds the memory a broken file can
// make us allocate; real fonts are far smaller (256x128 at most so far).
constexpr std::uint32_t kMaxAtlasSide = 4096;

Error error_at(std::string message, std::size_t offset) {
    return make_error(std::move(message) + " at offset " + std::to_string(offset));
}

bool has_magic(ByteView bytes, std::string_view magic) {
    return bytes.size() == magic.size() &&
           std::equal(bytes.begin(), bytes.end(), magic.begin(),
                      [](std::uint8_t b, char c) { return b == static_cast<unsigned char>(c); });
}

// One Windows-1252 byte as a Unicode code point.
char32_t from_windows1252(std::uint8_t byte) {
    const char c = static_cast<char>(byte);
    const std::string u = text::windows1252_to_utf8(std::string_view(&c, 1));
    // The conversion yields exactly one code point in the BMP: 1 to 3 UTF-8 bytes.
    auto b = [&](std::size_t i) { return static_cast<char32_t>(static_cast<unsigned char>(u[i])); };
    if (u.size() == 1) {
        return b(0);
    }
    if (u.size() == 2) {
        return ((b(0) & 0x1F) << 6) | (b(1) & 0x3F);
    }
    return ((b(0) & 0x0F) << 12) | ((b(1) & 0x3F) << 6) | (b(2) & 0x3F);
}

// --- .xff -------------------------------------------------------------------

constexpr std::string_view kXffMagic{"XFF\0", 4};
constexpr std::uint32_t kXffVersion = 1;
constexpr std::size_t kXffHeaderSize = 19;
constexpr std::size_t kXffGlyphSize = 1 + 16; // code byte + rectangle
constexpr std::uint32_t kXffAtlasWidth = 256; // not stored in the file
// Bytes 8..10: meaning unknown, identical in every known file.
constexpr std::array<std::uint8_t, 3> kXffUnknown = {1, 0, 0};

// --- .vfn -------------------------------------------------------------------

constexpr std::string_view kVfnMagic{"VFNT", 4};
constexpr std::uint32_t kVfnVersion = 3;
constexpr std::size_t kVfnSlots = 256;
constexpr std::size_t kVfnTableOffset = 16;

// .vfn atlas layout. The format stores each glyph as its own small bitmap; a
// renderer wants one texture per font, so the reader packs them into one atlas
// instead of keeping per-glyph images. Shelf packing: glyphs sorted by height
// (tallest first, ties in file order) and placed left to right in rows
// kVfnAtlasWidth pixels wide (wider if a glyph is), with kVfnPadding transparent
// pixels between glyphs and between rows so that filtered sampling does not
// bleed into neighbours. The per-glyph "source sheet" positions in the file are
// not reused: in the only known file their rectangles overlap.
constexpr std::uint32_t kVfnAtlasWidth = 256;
constexpr std::uint32_t kVfnPadding = 1;

struct VfnGlyph {
    std::uint16_t width = 0, height = 0, code = 0, y_offset = 0;
    ByteView pixels; // width * height * 3 bytes
};

// --- .def -------------------------------------------------------------------

constexpr std::size_t kDefRecordSize = 10;

} // namespace

Result<model::BitmapFont> read_xff(ByteView data) {
    ByteReader r(data);
    auto magic = r.bytes(4);
    if (!magic || !has_magic(*magic, kXffMagic)) {
        return make_error("not an XFF font (bad magic)");
    }
    auto version = r.u32();
    auto unknown = r.bytes(3);
    auto height = r.u32();
    auto count = r.u32();
    if (!version || !unknown || !height || !count) {
        return make_error("truncated XFF header (" + std::to_string(data.size()) + " bytes)");
    }
    if (*version != kXffVersion) {
        return make_error("unsupported XFF version " + std::to_string(*version));
    }
    if (!std::equal(unknown->begin(), unknown->end(), kXffUnknown.begin())) {
        return error_at("unexpected XFF header bytes", 8);
    }
    if (*height == 0 || *height > kMaxAtlasSide) {
        return error_at("implausible atlas height " + std::to_string(*height), 11);
    }
    if (*count == 0 || *count > 256) {
        return error_at("implausible glyph count " + std::to_string(*count), 15);
    }
    const std::size_t atlas_bytes = std::size_t{kXffAtlasWidth} * *height * 4;
    const std::size_t expected = kXffHeaderSize + kXffGlyphSize * *count + atlas_bytes;
    if (data.size() < expected) {
        return make_error("truncated XFF font: " + std::to_string(data.size()) + " of " +
                          std::to_string(expected) + " bytes");
    }
    if (data.size() > expected) {
        return make_error(std::to_string(data.size() - expected) + " trailing bytes after XFF font");
    }

    model::BitmapFont font;
    auto codes = r.bytes(*count);
    if (!codes) {
        return error_at("truncated character codes", r.position());
    }
    font.glyphs.reserve(*count);
    for (std::uint32_t i = 0; i < *count; ++i) {
        const std::size_t at = r.position();
        auto x = r.u32();
        auto y = r.u32();
        auto w = r.u32();
        auto h = r.u32();
        if (!x || !y || !w || !h) {
            return error_at("truncated glyph rectangle", at);
        }
        if (*x > kXffAtlasWidth || *w > kXffAtlasWidth - *x || *y > *height || *h > *height - *y) {
            return error_at("glyph " + std::to_string(i) + " rectangle outside the atlas", at);
        }
        font.glyphs.push_back(model::Glyph{from_windows1252((*codes)[i]), *x, *y, *w, *h, 0});
    }

    auto pixels = r.bytes(atlas_bytes);
    if (!pixels) {
        return error_at("truncated atlas", r.position());
    }
    // Pixels are 4 bytes, rows top to bottom (confirmed by glyph shapes). The
    // channel order cannot be told from the known files (every pixel is
    // 00000000 or FFFFFFFF); we read B, G, R, A like Direct3D's A8R8G8B8.
    model::Image atlas{kXffAtlasWidth, *height, std::vector<std::uint8_t>(atlas_bytes)};
    for (std::size_t i = 0; i < atlas_bytes; i += 4) {
        atlas.rgba[i + 0] = (*pixels)[i + 2];
        atlas.rgba[i + 1] = (*pixels)[i + 1];
        atlas.rgba[i + 2] = (*pixels)[i + 0];
        atlas.rgba[i + 3] = (*pixels)[i + 3];
    }
    font.atlas = std::move(atlas);
    return font;
}

Result<model::BitmapFont> read_vfn(ByteView data) {
    ByteReader r(data);
    auto magic = r.bytes(4);
    if (!magic || !has_magic(*magic, kVfnMagic)) {
        return make_error("not a VFNT font (bad magic)");
    }
    auto version = r.u32();
    auto reserved0 = r.u32();
    auto reserved1 = r.u32();
    if (!version || !reserved0 || !reserved1) {
        return make_error("truncated VFNT header (" + std::to_string(data.size()) + " bytes)");
    }
    if (*version != kVfnVersion) {
        return make_error("unsupported VFNT version " + std::to_string(*version));
    }
    if (*reserved0 != 0 || *reserved1 != 0) {
        return error_at("unexpected non-zero VFNT header bytes", 8);
    }
    // Per-code offset table. Its offsets are skewed (docs/formats/fonts.md), so
    // only its occupancy is used: it must name exactly the codes of the records.
    std::array<bool, kVfnSlots> in_table{};
    for (auto& slot : in_table) {
        auto offset = r.u32();
        if (!offset) {
            return error_at("truncated VFNT offset table", r.position());
        }
        slot = *offset != 0;
    }

    // Records run to the end of the file. Codes are unique and below 256, so
    // there are at most 256 records.
    std::vector<VfnGlyph> raw;
    std::array<bool, kVfnSlots> seen{};
    while (!r.at_end()) {
        const std::size_t at = r.position();
        auto w = r.u16();
        auto h = r.u16();
        auto code = r.u16();
        auto y_offset = r.u16();
        const bool src_ok = r.skip(8); // position in the generator's sheet; unused
        if (!w || !h || !code || !y_offset || !src_ok) {
            return error_at("truncated glyph record", at);
        }
        if (*code >= kVfnSlots) {
            return error_at("character code " + std::to_string(*code) + " out of range", at);
        }
        if (seen[*code]) {
            return error_at("duplicate character code " + std::to_string(*code), at);
        }
        seen[*code] = true;
        auto pixels = r.bytes(std::size_t{*w} * *h * 3);
        if (!pixels) {
            return error_at("truncated glyph pixels", at);
        }
        raw.push_back(VfnGlyph{*w, *h, *code, *y_offset, *pixels});
    }
    if (raw.empty()) {
        return make_error("VFNT font has no glyphs");
    }
    for (std::size_t c = 0; c < kVfnSlots; ++c) {
        if (in_table[c] != seen[c]) {
            return error_at("offset table entry for code " + std::to_string(c) + " does not match the glyphs",
                            kVfnTableOffset + 4 * c);
        }
    }

    // Pack (layout described at kVfnAtlasWidth).
    std::uint32_t atlas_width = kVfnAtlasWidth;
    for (const auto& g : raw) {
        atlas_width = std::max<std::uint32_t>(atlas_width, g.width);
    }
    if (atlas_width > kMaxAtlasSide) {
        return make_error("VFNT glyph wider than " + std::to_string(kMaxAtlasSide) + " pixels");
    }
    std::vector<std::size_t> order(raw.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return raw[a].height > raw[b].height; });

    model::BitmapFont font;
    font.glyphs.resize(raw.size());
    std::uint32_t x = 0, y = 0, row = 0;
    for (const std::size_t i : order) {
        const VfnGlyph& g = raw[i];
        if (x != 0 && x + g.width > atlas_width) {
            y += row + kVfnPadding;
            x = 0;
            row = 0;
        }
        if (y + g.height > kMaxAtlasSide) {
            return make_error("VFNT glyphs do not fit a " + std::to_string(kMaxAtlasSide) + " pixel atlas");
        }
        font.glyphs[i] = model::Glyph{from_windows1252(static_cast<std::uint8_t>(g.code)), x, y, g.width,
                                      g.height, static_cast<std::int32_t>(g.y_offset)};
        x += g.width + kVfnPadding;
        row = std::max<std::uint32_t>(row, g.height);
    }

    // Pixels are 3 bytes, rows top to bottom (confirmed by glyph shapes), white
    // glyphs on black. The channel order cannot be told from the known file; we
    // read B, G, R like Direct3D's R8G8B8. The format has no alpha: we use the
    // brightest channel, so the black background becomes transparent like the
    // other embedded fonts. How the original engine keys the background is unknown.
    const std::uint32_t atlas_height = std::max<std::uint32_t>(y + row, 1);
    model::Image atlas{atlas_width, atlas_height,
                       std::vector<std::uint8_t>(std::size_t{atlas_width} * atlas_height * 4)};
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const VfnGlyph& g = raw[i];
        const model::Glyph& placed = font.glyphs[i];
        for (std::size_t py = 0; py < g.height; ++py) {
            for (std::size_t px = 0; px < g.width; ++px) {
                const std::uint8_t* src = &g.pixels[(py * g.width + px) * 3];
                std::uint8_t* dst = &atlas.rgba[((placed.y + py) * atlas_width + placed.x + px) * 4];
                dst[0] = src[2];
                dst[1] = src[1];
                dst[2] = src[0];
                dst[3] = std::max({src[0], src[1], src[2]});
            }
        }
    }
    font.atlas = std::move(atlas);
    return font;
}

Result<model::BitmapFont> read_def(ByteView data) {
    if (data.empty()) {
        return make_error("empty glyph table");
    }
    if (data.size() % kDefRecordSize != 0) {
        return make_error("glyph table size " + std::to_string(data.size()) + " is not a multiple of " +
                          std::to_string(kDefRecordSize));
    }
    ByteReader r(data);
    model::BitmapFont font;
    font.glyphs.reserve(data.size() / kDefRecordSize);
    while (!r.at_end()) {
        const std::size_t at = r.position();
        auto code = r.u16();
        auto x1 = r.u16();
        auto y1 = r.u16();
        auto x2 = r.u16();
        auto y2 = r.u16();
        if (!code || !x1 || !y1 || !x2 || !y2) {
            return error_at("truncated glyph record", at);
        }
        if (*code >= 0xD800 && *code <= 0xDFFF) {
            return error_at("surrogate code unit " + std::to_string(*code), at);
        }
        // The right and bottom edges are exclusive: rectangles of neighbouring
        // glyphs touch, and some reach exactly the texture width.
        if (*x1 > *x2 || *y1 > *y2) {
            return error_at("inverted glyph rectangle", at);
        }
        font.glyphs.push_back(model::Glyph{static_cast<char32_t>(*code), *x1, *y1,
                                           static_cast<std::uint32_t>(*x2 - *x1),
                                           static_cast<std::uint32_t>(*y2 - *y1), 0});
    }
    return font;
}

} // namespace oe::codec::legacy
