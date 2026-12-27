// The BC1 encoder: sizes and mip chains, colours within what the format can hold, the two ways of
// making a mip level, and that the DDS writer and reader take its output.

#include "oe/codec/image/bc1.hpp"
#include "oe/codec/image/dds.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdlib>

namespace {

using namespace oe;
using codec::image::Bc1Options;
using codec::image::MipFilter;

model::Image make_image(std::uint32_t w, std::uint32_t h, auto colour) {
    model::Image image{w, h, std::vector<std::uint8_t>(std::size_t{w} * h * 4)};
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const auto [r, g, b] = colour(static_cast<int>(x), static_cast<int>(y));
            std::uint8_t* p = image.rgba.data() + (std::size_t{y} * w + x) * 4;
            p[0] = static_cast<std::uint8_t>(r);
            p[1] = static_cast<std::uint8_t>(g);
            p[2] = static_cast<std::uint8_t>(b);
            p[3] = 255;
        }
    }
    return image;
}

std::size_t chain_bytes(std::uint32_t w, std::uint32_t h, std::uint32_t levels) {
    std::size_t total = 0;
    for (std::uint32_t l = 0; l < levels; ++l) {
        total += model::texture_level_size(model::PixelFormat::Bc1, std::max(1u, w >> l), std::max(1u, h >> l));
    }
    return total;
}

int distance(const std::uint8_t* a, const std::uint8_t* b) {
    int worst = 0;
    for (int c = 0; c < 3; ++c) {
        worst = std::max(worst, std::abs(int{a[c]} - int{b[c]}));
    }
    return worst;
}

} // namespace

TEST_CASE("bc1: a picture gets its whole mip chain down to 1 x 1") {
    const auto image = make_image(64, 32, [](int, int) { return std::array<int, 3>{200, 100, 50}; });
    const auto texture = codec::image::encode_bc1(image);
    REQUIRE(texture.ok());
    CHECK(texture->format == model::PixelFormat::Bc1);
    CHECK(texture->width == 64);
    CHECK(texture->height == 32);
    CHECK(texture->mip_levels == 7); // 64, 32, 16, 8, 4, 2, 1
    CHECK(texture->data.size() == chain_bytes(64, 32, texture->mip_levels));

    // Every level is the colour again, within what 5-6-5 bits can say.
    for (const std::uint32_t min_size : {64u, 8u, 1u}) {
        const auto level = codec::image::decode_level(*texture, min_size);
        REQUIRE(level.ok());
        CHECK(std::max(level->width, level->height) >= min_size);
        for (std::size_t i = 0; i < std::size_t{level->width} * level->height; ++i) {
            const std::uint8_t want[3] = {200, 100, 50};
            CHECK(distance(level->rgba.data() + i * 4, want) <= 8);
        }
    }
}

TEST_CASE("bc1: no mips is level 0 alone; sizes off the block grid are padded") {
    const auto image = make_image(10, 6, [](int x, int y) { return std::array<int, 3>{x * 20, y * 40, 90}; });
    Bc1Options flat;
    flat.mips = false;
    const auto one = codec::image::encode_bc1(image, flat);
    REQUIRE(one.ok());
    CHECK(one->mip_levels == 1);
    CHECK(one->data.size() == chain_bytes(10, 6, 1));
    CHECK(one->data.size() == 3 * 2 * 8);

    const auto all = codec::image::encode_bc1(image);
    REQUIRE(all.ok());
    CHECK(all->mip_levels == 4); // 10 x 6, 5 x 3, 2 x 1, 1 x 1
    CHECK(all->data.size() == chain_bytes(10, 6, 4));
    const auto back = codec::image::decode_level(*all, 10);
    REQUIRE(back.ok());
    CHECK(back->width == 10);
    CHECK(back->height == 6);
}

TEST_CASE("bc1: a smooth picture comes back close") {
    const auto image = make_image(64, 64, [](int x, int y) { return std::array<int, 3>{x * 4, y * 4, (x + y) * 2}; });
    const auto texture = codec::image::encode_bc1(image);
    REQUIRE(texture.ok());
    const auto back = codec::image::decode_level(*texture, 64);
    REQUIRE(back.ok());
    REQUIRE(back->width == 64);
    long total = 0;
    int worst = 0;
    for (std::size_t i = 0; i < 64 * 64; ++i) {
        const int d = distance(back->rgba.data() + i * 4, image.rgba.data() + i * 4);
        total += d;
        worst = std::max(worst, d);
    }
    // 5-6-5 bits alone are 4, 2 and 4 off at worst; the encoder should stay near that.
    CHECK(static_cast<double>(total) / (64 * 64) <= 6.0);
    CHECK(worst <= 24);
}

TEST_CASE("bc1: mip levels average in linear light or in the 8-bit values, as asked") {
    // Columns of black and white: the next level is grey, brighter in linear light.
    const auto image = make_image(16, 16, [](int x, int) {
        const int v = (x % 2) ? 255 : 0;
        return std::array<int, 3>{v, v, v};
    });
    Bc1Options linear;
    linear.filter = MipFilter::LinearLight;
    Bc1Options plain;
    plain.filter = MipFilter::Srgb;
    const auto a = codec::image::encode_bc1(image, linear);
    const auto b = codec::image::encode_bc1(image, plain);
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    const auto top_a = codec::image::decode_level(*a, 1);
    const auto top_b = codec::image::decode_level(*b, 1);
    REQUIRE(top_a.ok());
    REQUIRE(top_b.ok());
    REQUIRE(top_a->width == 1);
    REQUIRE(top_b->width == 1);
    CHECK(std::abs(int{top_a->rgba[0]} - 188) <= 8); // 0.5 in linear light is 188 of 255
    CHECK(std::abs(int{top_b->rgba[0]} - 128) <= 8);
    // Level 0 does not depend on it.
    CHECK(std::equal(a->data.begin(), a->data.begin() + 8 * 16, b->data.begin()));
}

TEST_CASE("bc1: the DDS writer and reader keep what the encoder made") {
    const auto image = make_image(32, 32, [](int x, int y) { return std::array<int, 3>{x * 8, 255 - y * 8, 60}; });
    const auto texture = codec::image::encode_bc1(image);
    REQUIRE(texture.ok());
    const auto file = codec::image::write_dds_bc(*texture);
    REQUIRE(file.ok());
    const auto back = codec::image::read_dds(*file);
    REQUIRE(back.ok());
    CHECK(*back == *texture);
}

TEST_CASE("bc1: nothing to encode is an error") {
    CHECK_FALSE(codec::image::encode_bc1(model::Image{}).ok());
    CHECK_FALSE(codec::image::encode_bc1(model::Image{4, 4, {}}).ok());
}

TEST_CASE("bc3: a mip chain is encoded level for level and the DDS keeps it") {
    // An 8 x 8 chain whose left half is see-through and right half solid, every level flat.
    model::Texture chain{model::PixelFormat::Rgba8, 8, 8, {}, 4};
    for (std::uint32_t side = 8; side != 0; side /= 2) {
        for (std::uint32_t y = 0; y < side; ++y) {
            for (std::uint32_t x = 0; x < side; ++x) {
                const std::uint8_t pixel[4] = {200, 100, 50, static_cast<std::uint8_t>(x < side / 2 ? 0 : 255)};
                chain.data.edit().insert(chain.data.edit().end(), pixel, pixel + 4);
            }
        }
    }
    const auto texture = codec::image::encode_bc_levels(chain, model::PixelFormat::Bc3);
    REQUIRE(texture.ok());
    CHECK(texture->format == model::PixelFormat::Bc3);
    CHECK(texture->mip_levels == 4);
    CHECK(texture->data.size() == (4 + 1 + 1 + 1) * 16);

    const auto top = codec::image::decode_level(*texture, 8);
    REQUIRE(top.ok());
    for (std::size_t i = 0; i < 64; ++i) {
        CHECK(int{top->rgba[i * 4 + 3]} == (i % 8 < 4 ? 0 : 255));
        const std::uint8_t want[3] = {200, 100, 50};
        CHECK(distance(top->rgba.data() + i * 4, want) <= 8);
    }

    const auto file = codec::image::write_dds_bc(*texture);
    REQUIRE(file.ok());
    const auto back = codec::image::read_dds(*file);
    REQUIRE(back.ok());
    CHECK(*back == *texture);
}

TEST_CASE("bc3: a chain that does not fit its size is an error") {
    model::Texture chain{model::PixelFormat::Rgba8, 4, 4, Bytes(10), 1};
    CHECK_FALSE(codec::image::encode_bc_levels(chain, model::PixelFormat::Bc3).ok());
    chain.data.edit().assign(64, 0);
    CHECK_FALSE(codec::image::encode_bc_levels(chain, model::PixelFormat::Rgba8).ok());
}
