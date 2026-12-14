#include "oe/codec/legacy/fonts.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>

using namespace oe;
using namespace oe::codec::legacy;
using namespace oe::model;

namespace {

void put_u16(Bytes& b, std::uint32_t v) {
    b.push_back(static_cast<std::uint8_t>(v));
    b.push_back(static_cast<std::uint8_t>(v >> 8));
}

void put_u32(Bytes& b, std::uint32_t v) {
    put_u16(b, v & 0xFFFF);
    put_u16(b, v >> 16);
}

// --- .xff: magic, version, 3 unknown bytes, atlas height, count, codes, rects, 256 x h x 4 pixels.

struct XffGlyph {
    std::uint8_t code;
    std::uint32_t x, y, w, h;
};

constexpr std::uint32_t kXffHeight = 2;

Bytes make_xff(std::initializer_list<XffGlyph> glyphs) {
    Bytes b = {'X', 'F', 'F', 0};
    put_u32(b, 1);
    b.insert(b.end(), {1, 0, 0});
    put_u32(b, kXffHeight);
    put_u32(b, static_cast<std::uint32_t>(glyphs.size()));
    for (const auto& g : glyphs) {
        b.push_back(g.code);
    }
    for (const auto& g : glyphs) {
        put_u32(b, g.x);
        put_u32(b, g.y);
        put_u32(b, g.w);
        put_u32(b, g.h);
    }
    b.resize(b.size() + 256 * kXffHeight * 4, 0);
    return b;
}

Bytes sample_xff() {
    Bytes b = make_xff({{'A', 0, 0, 2, 2}, {0x80, 2, 0, 1, 2}, {0xE4, 3, 1, 4, 1}});
    // First pixel in file order B, G, R, A; last pixel opaque white.
    const std::size_t atlas = b.size() - 256 * kXffHeight * 4;
    b[atlas + 0] = 0x10;
    b[atlas + 1] = 0x20;
    b[atlas + 2] = 0x30;
    b[atlas + 3] = 0x40;
    std::fill(b.end() - 4, b.end(), std::uint8_t{0xFF});
    return b;
}

// --- .vfn: magic, version, 2 reserved u32, 256-slot offset table, records to EOF.

struct VfnGlyph {
    std::uint16_t w, h, code, y_offset;
    std::uint8_t fill; // every channel of every pixel
};

Bytes make_vfn(std::initializer_list<VfnGlyph> glyphs) {
    Bytes b = {'V', 'F', 'N', 'T'};
    put_u32(b, 3);
    put_u32(b, 0);
    put_u32(b, 0);
    std::array<std::uint32_t, 256> table{};
    for (const auto& g : glyphs) {
        table[g.code] = 0x410; // any non-zero value: the real offsets are skewed
    }
    for (auto v : table) {
        put_u32(b, v);
    }
    for (const auto& g : glyphs) {
        put_u16(b, g.w);
        put_u16(b, g.h);
        put_u16(b, g.code);
        put_u16(b, g.y_offset);
        put_u32(b, 99); // source position, ignored
        put_u32(b, 77);
        b.resize(b.size() + std::size_t{g.w} * g.h * 3, g.fill);
    }
    return b;
}

// --- .def: 10-byte records code, x1, y1, x2, y2.

Bytes make_def(std::initializer_list<std::array<std::uint16_t, 5>> records) {
    Bytes b;
    for (const auto& r : records) {
        for (auto v : r) {
            put_u16(b, v);
        }
    }
    return b;
}

const std::uint8_t* pixel(const Image& img, std::uint32_t x, std::uint32_t y) {
    return &img.rgba[(std::size_t{y} * img.width + x) * 4];
}

} // namespace

TEST_CASE("xff: glyphs, Windows-1252 codes and atlas") {
    auto font = read_xff(sample_xff());
    REQUIRE(font.ok());
    REQUIRE(font->glyphs.size() == 3);
    CHECK(font->glyphs[0] == Glyph{U'A', 0, 0, 2, 2, 0});
    CHECK(font->glyphs[1] == Glyph{U'\u20AC', 2, 0, 1, 2, 0}); // byte 0x80 is the euro sign
    CHECK(font->glyphs[2].codepoint == U'\u00E4');
    CHECK(font->find(U'\u20AC') == &font->glyphs[1]);
    CHECK(font->find(U'B') == nullptr);
    CHECK(font->atlas_reference.empty());
    REQUIRE(font->atlas.has_value());
    const Image& atlas = *font->atlas;
    CHECK(atlas.width == 256);
    CHECK(atlas.height == kXffHeight);
    CHECK(atlas.valid());
    const std::uint8_t* first = pixel(atlas, 0, 0);
    CHECK(first[0] == 0x30);
    CHECK(first[1] == 0x20);
    CHECK(first[2] == 0x10);
    CHECK(first[3] == 0x40);
    const std::uint8_t* last = pixel(atlas, 255, kXffHeight - 1);
    CHECK((last[0] == 0xFF && last[1] == 0xFF && last[2] == 0xFF && last[3] == 0xFF));
}

TEST_CASE("xff: undefined Windows-1252 bytes keep their C1 value") {
    auto font = read_xff(make_xff({{0x81, 0, 0, 1, 1}, {0x9F, 0, 0, 1, 1}}));
    REQUIRE(font.ok());
    CHECK(font->glyphs[0].codepoint == U'\u0081');
    CHECK(font->glyphs[1].codepoint == U'\u0178');
}

TEST_CASE("xff: every truncation fails cleanly") {
    const Bytes data = sample_xff();
    for (std::size_t n = 0; n < data.size(); ++n) {
        CHECK_FALSE(read_xff(ByteView(data).first(n)).ok());
    }
}

TEST_CASE("xff: rejects bad magic, version, unknown header bytes, bad rects and trailing bytes") {
    const Bytes good = sample_xff();
    auto with = [&](std::size_t offset, std::uint8_t value) {
        Bytes b = good;
        b[offset] = value;
        return b;
    };
    CHECK_FALSE(read_xff(with(0, 'Y')).ok());
    CHECK_FALSE(read_xff(with(4, 2)).ok());  // version
    CHECK_FALSE(read_xff(with(8, 0)).ok());  // unknown bytes 01 00 00
    CHECK_FALSE(read_xff(with(10, 1)).ok()); // unknown bytes 01 00 00
    CHECK_FALSE(read_xff(make_xff({{'A', 255, 0, 2, 1}})).ok()); // past the right edge
    CHECK_FALSE(read_xff(make_xff({{'A', 0, 1, 1, 2}})).ok());   // past the bottom edge
    CHECK_FALSE(read_xff(make_xff({})).ok());                    // no glyphs
    Bytes longer = good;
    longer.push_back(0);
    CHECK_FALSE(read_xff(longer).ok());
    CHECK_FALSE(read_vfn(good).ok());
}

TEST_CASE("vfn: glyphs with y offsets packed into one atlas") {
    auto font = read_vfn(make_vfn({{2, 3, 'A', 1, 0xFF}, {3, 1, 0x80, 0, 0x00}}));
    REQUIRE(font.ok());
    REQUIRE(font->glyphs.size() == 2);
    CHECK(font->glyphs[0] == Glyph{U'A', 0, 0, 2, 3, 1});
    CHECK(font->glyphs[1] == Glyph{U'\u20AC', 3, 0, 3, 1, 0}); // after one pixel of padding
    REQUIRE(font->atlas.has_value());
    const Image& atlas = *font->atlas;
    CHECK(atlas.width == 256);
    CHECK(atlas.height == 3);
    CHECK(atlas.valid());
    const std::uint8_t* white = pixel(atlas, 1, 2);
    CHECK((white[0] == 0xFF && white[1] == 0xFF && white[2] == 0xFF && white[3] == 0xFF));
    const std::uint8_t* black = pixel(atlas, 3, 0); // black glyph pixel becomes transparent
    CHECK((black[0] == 0 && black[1] == 0 && black[2] == 0 && black[3] == 0));
    const std::uint8_t* pad = pixel(atlas, 2, 0);
    CHECK(pad[3] == 0);
}

TEST_CASE("vfn: channel order and alpha from the brightest channel") {
    Bytes b = make_vfn({{1, 1, 'x', 0, 0}});
    // The single pixel is the last 3 bytes: B, G, R.
    b[b.size() - 3] = 0x10;
    b[b.size() - 2] = 0x80;
    b[b.size() - 1] = 0x30;
    auto font = read_vfn(b);
    REQUIRE(font.ok());
    const std::uint8_t* p = pixel(*font->atlas, 0, 0);
    CHECK(p[0] == 0x30);
    CHECK(p[1] == 0x80);
    CHECK(p[2] == 0x10);
    CHECK(p[3] == 0x80);
}

TEST_CASE("vfn: tallest glyphs first, rows wrap at the atlas width") {
    auto font = read_vfn(make_vfn({{100, 1, 'a', 0, 0xFF}, {100, 2, 'b', 0, 0xFF}, {100, 3, 'c', 0, 0xFF}}));
    REQUIRE(font.ok());
    CHECK(font->glyphs[2] == Glyph{U'c', 0, 0, 100, 3, 0});
    CHECK(font->glyphs[1] == Glyph{U'b', 101, 0, 100, 2, 0});
    CHECK(font->glyphs[0] == Glyph{U'a', 0, 4, 100, 1, 0});
    CHECK(font->atlas->height == 5);
    CHECK(font->atlas->valid());
}

TEST_CASE("vfn: a glyph wider than the default atlas widens it") {
    auto font = read_vfn(make_vfn({{300, 1, 'w', 0, 0xFF}}));
    REQUIRE(font.ok());
    CHECK(font->atlas->width == 300);
}

TEST_CASE("vfn: every truncation fails cleanly") {
    const Bytes data = make_vfn({{2, 3, 'A', 1, 0xFF}, {3, 1, 0x80, 0, 0x00}});
    for (std::size_t n = 0; n < data.size(); ++n) {
        CHECK_FALSE(read_vfn(ByteView(data).first(n)).ok());
    }
}

TEST_CASE("vfn: rejects bad magic, version, reserved bytes, table mismatch and bad codes") {
    const Bytes good = make_vfn({{1, 1, 'A', 0, 0xFF}});
    auto with = [&](std::size_t offset, std::uint8_t value) {
        Bytes b = good;
        b[offset] = value;
        return b;
    };
    CHECK(read_vfn(good).ok());
    CHECK_FALSE(read_vfn(with(0, 'X')).ok());
    CHECK_FALSE(read_vfn(with(4, 2)).ok());                 // version
    CHECK_FALSE(read_vfn(with(8, 1)).ok());                 // reserved
    CHECK_FALSE(read_vfn(with(15, 1)).ok());                // reserved
    CHECK_FALSE(read_vfn(with(16 + 4 * 'B', 1)).ok());      // table names a code without a glyph
    Bytes no_entry = good;
    std::fill_n(no_entry.begin() + 16 + 4 * 'A', 4, std::uint8_t{0});
    CHECK_FALSE(read_vfn(no_entry).ok()); // glyph without a table entry
    CHECK_FALSE(read_vfn(make_vfn({})).ok());               // no glyphs
    CHECK_FALSE(read_vfn(make_vfn({{1, 1, 'A', 0, 0}, {1, 1, 'A', 0, 0}})).ok()); // duplicate
    Bytes big_code = good;
    big_code[0x410 + 5] = 1; // code 0x141
    CHECK_FALSE(read_vfn(big_code).ok());
    CHECK_FALSE(read_xff(good).ok());
}

TEST_CASE("def: UCS-2 codes and exclusive rectangles, no embedded atlas") {
    auto font = read_def(
        make_def({{0, 0, 0, 12, 15}, {'A', 12, 0, 20, 15}, {0x20AC, 20, 15, 30, 30}, {0, 30, 0, 31, 15}}));
    REQUIRE(font.ok());
    REQUIRE(font->glyphs.size() == 4);
    CHECK(font->glyphs[1] == Glyph{U'A', 12, 0, 8, 15, 0});
    CHECK(font->glyphs[2] == Glyph{U'\u20AC', 20, 15, 10, 15, 0});
    CHECK(font->find(0) == &font->glyphs[0]); // repeated filler code: first wins
    CHECK_FALSE(font->atlas.has_value());
    CHECK(font->atlas_reference.empty());
}

TEST_CASE("def: truncation fails unless it ends on a record boundary") {
    const Bytes data = make_def({{'A', 0, 0, 1, 1}, {'B', 1, 0, 2, 1}, {'C', 2, 0, 3, 1}});
    for (std::size_t n = 0; n < data.size(); ++n) {
        auto font = read_def(ByteView(data).first(n));
        // The format has no header or count: a prefix of whole records is itself a valid table.
        if (n != 0 && n % 10 == 0) {
            REQUIRE(font.ok());
            CHECK(font->glyphs.size() == n / 10);
        } else {
            CHECK_FALSE(font.ok());
        }
    }
}

TEST_CASE("def: rejects surrogates and inverted rectangles") {
    CHECK_FALSE(read_def(make_def({{0xD800, 0, 0, 1, 1}})).ok());
    CHECK_FALSE(read_def(make_def({{0xDFFF, 0, 0, 1, 1}})).ok());
    CHECK_FALSE(read_def(make_def({{'A', 2, 0, 1, 1}})).ok());
    CHECK_FALSE(read_def(make_def({{'A', 0, 2, 1, 1}})).ok());
    CHECK(read_def(make_def({{'A', 1, 1, 1, 1}})).ok()); // empty rectangle is allowed
}
