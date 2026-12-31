#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"

#include <doctest/doctest.h>

#include <cstring>
#include <string>

namespace {

using oe::Bytes;
using oe::model::PixelFormat;

void put32(Bytes& b, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        b[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
    }
}

// A DDS header with the given size, mip count and pixel format fields.
Bytes header(std::uint32_t w, std::uint32_t h, std::uint32_t mips, std::uint32_t pf_flags, const char* fourcc,
             std::uint32_t bits = 0, std::uint32_t r = 0, std::uint32_t g = 0, std::uint32_t b = 0,
             std::uint32_t a = 0) {
    Bytes d(128, 0);
    std::memcpy(d.data(), "DDS ", 4);
    put32(d, 4, 124);
    put32(d, 8, 0x1007 | (mips > 1 ? 0x20000 : 0));
    put32(d, 12, h);
    put32(d, 16, w);
    put32(d, 28, mips);
    put32(d, 76, 32);
    put32(d, 80, pf_flags);
    if (fourcc) {
        std::memcpy(&d[84], fourcc, 4);
    }
    put32(d, 88, bits);
    put32(d, 92, r);
    put32(d, 96, g);
    put32(d, 100, b);
    put32(d, 104, a);
    return d;
}

} // namespace

TEST_CASE("DDS: block-compressed data stays compressed, with its mip levels") {
    Bytes d = header(16, 8, 3, 0x4, "DXT1");
    // Levels 16x8, 8x4, 4x2 = 4x2, 2x1, 1x1 blocks of 8 bytes.
    d.resize(d.size() + (8 + 2 + 1) * 8, 0xab);
    auto t = oe::codec::image::read_dds(d);
    REQUIRE(t.ok());
    CHECK(t->format == PixelFormat::Bc1);
    CHECK(t->width == 16);
    CHECK(t->height == 8);
    CHECK(t->mip_levels == 3);
    CHECK(t->data.size() == 88);

    // A cut-off mip chain keeps the complete levels.
    d.resize(d.size() - 1);
    t = oe::codec::image::read_dds(d);
    REQUIRE(t.ok());
    CHECK(t->mip_levels == 2);
    CHECK(t->data.size() == 80);

    Bytes d3 = header(4, 4, 1, 0x4, "DXT3");
    d3.resize(d3.size() + 16);
    CHECK(oe::codec::image::read_dds(d3)->format == PixelFormat::Bc2);
    Bytes d5 = header(4, 4, 1, 0x4, "DXT5");
    d5.resize(d5.size() + 16);
    CHECK(oe::codec::image::read_dds(d5)->format == PixelFormat::Bc3);
}

TEST_CASE("DDS: uncompressed layouts become RGBA8") {
    SUBCASE("A8R8G8B8") {
        Bytes d = header(2, 1, 1, 0x41, nullptr, 32, 0xff0000, 0xff00, 0xff, 0xff000000);
        d.insert(d.end(), {0x30, 0x20, 0x10, 0x80, 0x03, 0x02, 0x01, 0xff}); // B G R A
        auto t = oe::codec::image::read_dds(d);
        REQUIRE(t.ok());
        CHECK(t->format == PixelFormat::Rgba8);
        CHECK(t->data == Bytes{0x10, 0x20, 0x30, 0x80, 0x01, 0x02, 0x03, 0xff});
    }
    SUBCASE("X8R8G8B8 is opaque") {
        Bytes d = header(1, 1, 1, 0x40, nullptr, 32, 0xff0000, 0xff00, 0xff, 0xff000000);
        d.insert(d.end(), {0x30, 0x20, 0x10, 0x00});
        CHECK(oe::codec::image::read_dds(d)->data == Bytes{0x10, 0x20, 0x30, 0xff});
    }
    SUBCASE("R8G8B8") {
        Bytes d = header(1, 1, 1, 0x40, nullptr, 24, 0xff0000, 0xff00, 0xff, 0);
        d.insert(d.end(), {0x30, 0x20, 0x10});
        CHECK(oe::codec::image::read_dds(d)->data == Bytes{0x10, 0x20, 0x30, 0xff});
    }
    SUBCASE("A4R4G4B4 widens 4-bit channels") {
        Bytes d = header(1, 1, 1, 0x41, nullptr, 16, 0xf00, 0xf0, 0xf, 0xf000);
        d.insert(d.end(), {0x21, 0xf0}); // A=f R=0 G=2 B=1
        CHECK(oe::codec::image::read_dds(d)->data == Bytes{0x00, 0x22, 0x11, 0xff});
    }
}

TEST_CASE("DDS: malformed and unsupported files fail") {
    CHECK_FALSE(oe::codec::image::is_dds(Bytes{'D', 'D', 'S'}));
    CHECK_FALSE(oe::codec::image::read_dds(Bytes{'D', 'D', 'S', ' ', 1, 2}).ok());
    Bytes ati = header(4, 4, 1, 0x4, "ATI1"); // ATI2 is BC5, which is read
    ati.resize(ati.size() + 16);
    auto r = oe::codec::image::read_dds(ati);
    REQUIRE_FALSE(r.ok());
    CHECK(r.error().message.find("ATI1") != std::string::npos);
    CHECK_FALSE(oe::codec::image::read_dds(header(4, 4, 1, 0x4, "DXT1")).ok()); // no data
}

TEST_CASE("PNG written and read back") {
    oe::model::Image img{3, 2, {}};
    for (std::uint8_t i = 0; i < 24; ++i) {
        img.rgba.push_back(static_cast<std::uint8_t>(i * 10));
    }
    auto png = oe::codec::image::write_png(img);
    REQUIRE(png.ok());
    auto back = oe::codec::image::read_image(*png);
    REQUIRE(back.ok());
    CHECK(*back == img);
    CHECK_FALSE(oe::codec::image::read_image(Bytes{1, 2, 3, 4}).ok());
}

TEST_CASE("DDS: a level of a compressed texture decodes to pixels") {
    Bytes d = header(8, 8, 2, 0x4, "DXT1");
    // Every block: both colours, red and blue; the pixels of the first row blue, the rest red.
    const std::uint8_t block[8] = {0x00, 0xf8, 0x1f, 0x00, 0x55, 0x00, 0x00, 0x00};
    for (int i = 0; i < 4 + 1; ++i) {
        d.insert(d.end(), block, block + 8);
    }
    const auto t = oe::codec::image::read_dds(d);
    REQUIRE(t.ok());
    const auto full = oe::codec::image::decode_level(*t, 8);
    REQUIRE(full.ok());
    CHECK(full->width == 8);
    CHECK(full->rgba[2] == 255);         // first row: blue
    CHECK(full->rgba[8 * 4 + 0] == 255); // second row: red
    const auto small = oe::codec::image::decode_level(*t, 3);
    REQUIRE(small.ok());
    CHECK(small->width == 4); // the smallest level still at least 3
}
