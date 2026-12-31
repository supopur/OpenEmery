// BC5 and BC7 (oe/codec/image/block.hpp) and their DDS files.

#include "oe/codec/image/block.hpp"
#include "oe/codec/image/dds.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <bit>
#include <cstdlib>

namespace {

using oe::model::PixelFormat;
using oe::model::Texture;

// A smooth gradient with its whole mip chain.
Texture gradient(std::uint32_t width, std::uint32_t height) {
    Texture t;
    t.width = width;
    t.height = height;
    t.mip_levels = static_cast<std::uint32_t>(std::bit_width(std::max(width, height)));
    auto& data = t.data.edit();
    for (std::uint32_t l = 0; l < t.mip_levels; ++l) {
        const std::uint32_t w = std::max(1u, width >> l), h = std::max(1u, height >> l);
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                data.push_back(static_cast<std::uint8_t>(40 + x * 3));
                data.push_back(static_cast<std::uint8_t>(60 + y * 3));
                data.push_back(100);
                data.push_back(255);
            }
        }
    }
    return t;
}

// The largest difference of level 0 over the first `channels`.
int worst(const Texture& source, const oe::model::Image& decoded, int channels) {
    int out = 0;
    for (std::size_t i = 0; i < decoded.rgba.size(); ++i) {
        if (static_cast<int>(i % 4) < channels) {
            out = std::max(out, std::abs(static_cast<int>(source.data[i]) - static_cast<int>(decoded.rgba[i])));
        }
    }
    return out;
}

} // namespace

TEST_CASE("block compression: BC7 and BC5 decode close to the source, at odd sizes too") {
    const std::pair<std::uint32_t, std::uint32_t> sizes[] = {{16, 16}, {5, 3}, {1, 1}, {13, 40}};
    for (const auto& [w, h] : sizes) {
        CAPTURE(w);
        CAPTURE(h);
        const Texture source = gradient(w, h);
        for (const PixelFormat format : {PixelFormat::Bc7, PixelFormat::Bc5}) {
            const auto packed = oe::codec::image::encode_blocks(source, format, format == PixelFormat::Bc7);
            REQUIRE(packed.ok());
            CHECK(packed->format == format);
            CHECK(packed->mip_levels == source.mip_levels);
            const auto back = oe::codec::image::decode_level(*packed, 100000);
            REQUIRE(back.ok());
            REQUIRE(back->width == w);
            REQUIRE(back->height == h);
            if (format == PixelFormat::Bc7) {
                CHECK(worst(source, *back, 4) <= 8);
            } else {
                CHECK(worst(source, *back, 2) <= 4);
                CHECK(back->rgba[2] == 0);
                CHECK(back->rgba[3] == 255);
            }
        }
    }
}

TEST_CASE("block compression: input that does not fit is refused") {
    const Texture good = gradient(8, 8);
    CHECK_FALSE(oe::codec::image::encode_blocks(good, PixelFormat::Bc1, true).ok());
    Texture t = good;
    t.format = PixelFormat::Bc7;
    CHECK_FALSE(oe::codec::image::encode_blocks(t, PixelFormat::Bc7, true).ok());
    t = good;
    t.width = 0;
    CHECK_FALSE(oe::codec::image::encode_blocks(t, PixelFormat::Bc7, true).ok());
    t = good;
    t.data.edit().pop_back();
    CHECK_FALSE(oe::codec::image::encode_blocks(t, PixelFormat::Bc7, true).ok());
    t = good;
    t.mip_levels = 9;
    CHECK_FALSE(oe::codec::image::encode_blocks(t, PixelFormat::Bc5, false).ok());
}

TEST_CASE("block compression: DDS files of BC5 and BC7 read back the same") {
    for (const PixelFormat format : {PixelFormat::Bc7, PixelFormat::Bc5}) {
        const auto packed = oe::codec::image::encode_blocks(gradient(20, 12), format, false);
        REQUIRE(packed.ok());
        const auto file = oe::codec::image::write_dds_bc(*packed);
        REQUIRE(file.ok());
        const auto back = oe::codec::image::read_dds(*file);
        REQUIRE(back.ok());
        CHECK(*back == *packed);
        CHECK_FALSE(oe::codec::image::read_dds(oe::ByteView(file->data(), 140)).ok());
    }
}
