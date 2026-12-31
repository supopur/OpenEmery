// OpenEXR pictures (oe/codec/image/exr.hpp), from small uncompressed files built by hand.

#include "oe/codec/image/exr.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

using oe::Bytes;

constexpr std::uint16_t kQuarter = 0x3400, kHalf = 0x3800, kOne = 0x3c00, kTwo = 0x4000, kNan = 0x7e00;

struct Channel {
    std::string name;
    std::vector<std::uint16_t> half; // width * height values, or
    std::vector<float> full;         // the same as 32-bit floats
};

void put_u32(Bytes& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

void put_text(Bytes& b, const std::string& s) {
    b.insert(b.end(), s.begin(), s.end());
    b.push_back(0);
}

void put_float(Bytes& b, float v) {
    std::uint32_t u;
    std::memcpy(&u, &v, 4);
    put_u32(b, u);
}

void attribute(Bytes& b, const char* name, const char* type, const Bytes& value) {
    put_text(b, name);
    put_text(b, type);
    put_u32(b, static_cast<std::uint32_t>(value.size()));
    b.insert(b.end(), value.begin(), value.end());
}

// A flat scanline file without compression. `channels` are in alphabetical order.
Bytes exr(std::uint32_t width, std::uint32_t height, const std::vector<Channel>& channels) {
    Bytes b{0x76, 0x2f, 0x31, 0x01};
    put_u32(b, 2);
    Bytes list;
    for (const Channel& c : channels) {
        put_text(list, c.name);
        put_u32(list, c.full.empty() ? 1 : 2);
        put_u32(list, 0); // linear and reserved
        put_u32(list, 1);
        put_u32(list, 1);
    }
    list.push_back(0);
    attribute(b, "channels", "chlist", list);
    attribute(b, "compression", "compression", {0});
    Bytes window;
    for (const std::uint32_t v : {0u, 0u, width - 1, height - 1}) put_u32(window, v);
    attribute(b, "dataWindow", "box2i", window);
    attribute(b, "displayWindow", "box2i", window);
    attribute(b, "lineOrder", "lineOrder", {0});
    Bytes one;
    put_float(one, 1);
    attribute(b, "pixelAspectRatio", "float", one);
    attribute(b, "screenWindowCenter", "v2f", Bytes(8, 0));
    attribute(b, "screenWindowWidth", "float", one);
    b.push_back(0);

    std::size_t line = 0;
    for (const Channel& c : channels) line += width * (c.full.empty() ? 2u : 4u);
    const std::size_t first = b.size() + std::size_t{height} * 8;
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::size_t at = first + y * (8 + line);
        put_u32(b, static_cast<std::uint32_t>(at));
        put_u32(b, 0);
    }
    for (std::uint32_t y = 0; y < height; ++y) {
        put_u32(b, y);
        put_u32(b, static_cast<std::uint32_t>(line));
        for (const Channel& c : channels) {
            for (std::uint32_t x = 0; x < width; ++x) {
                const std::size_t i = std::size_t{y} * width + x;
                if (c.full.empty()) {
                    b.push_back(static_cast<std::uint8_t>(c.half[i]));
                    b.push_back(static_cast<std::uint8_t>(c.half[i] >> 8));
                } else {
                    put_float(b, c.full[i]);
                }
            }
        }
    }
    return b;
}

bool near(std::uint8_t a, int b) {
    return std::abs(static_cast<int>(a) - b) <= 1;
}

} // namespace

TEST_CASE("EXR: half colour, data or sRGB, values outside 0..1 cut") {
    // Two pixels; channels B, G, R.
    const Bytes file = exr(2, 1, {{"B", {kTwo, kNan}, {}}, {"G", {kQuarter, kOne}, {}}, {"R", {kHalf, kOne}, {}}});
    CHECK(oe::codec::image::is_exr(file));
    const auto size = oe::codec::image::exr_size(file);
    REQUIRE(size.ok());
    CHECK(size->width == 2);
    CHECK(size->height == 1);
    const auto data = oe::codec::image::read_exr(file, false);
    REQUIRE_MESSAGE(data.ok(), (data.ok() ? std::string() : data.error().message));
    REQUIRE(data->rgba.size() == 8);
    CHECK(near(data->rgba[0], 128));
    CHECK(near(data->rgba[1], 64));
    CHECK(data->rgba[2] == 255);
    CHECK(data->rgba[3] == 255);
    CHECK(data->rgba[6] == 0); // not a number
    const auto colour = oe::codec::image::read_exr(file, true);
    REQUIRE(colour.ok());
    CHECK(near(colour->rgba[0], 188));
    CHECK(near(colour->rgba[1], 137));
}

TEST_CASE("EXR: a single float channel is grey") {
    const Bytes file = exr(2, 1, {{"Y", {}, {0.5f, 7.0f}}});
    const auto image = oe::codec::image::read_exr(file, false);
    REQUIRE(image.ok());
    for (std::size_t c = 0; c < 3; ++c) {
        CHECK(near(image->rgba[c], 128));
        CHECK(image->rgba[4 + c] == 255);
    }
    CHECK(image->rgba[3] == 255);
}

TEST_CASE("EXR: a picture above max_side is halved") {
    std::vector<float> values;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) values.push_back(x < 2 ? (y % 2 ? 1.0f : 0.0f) : 1.0f);
    }
    const Bytes file = exr(4, 4, {{"Y", {}, values}});
    const auto image = oe::codec::image::read_exr(file, false, 2);
    REQUIRE(image.ok());
    REQUIRE(image->width == 2);
    REQUIRE(image->height == 2);
    CHECK(near(image->rgba[0], 128));
    CHECK(image->rgba[4] == 255);
}

TEST_CASE("EXR: cut off or foreign data is an error") {
    const Bytes file = exr(4, 4, {{"Y", {}, std::vector<float>(16, 0.5f)}});
    REQUIRE(oe::codec::image::read_exr(file, false).ok());
    CHECK_FALSE(oe::codec::image::read_exr(oe::ByteView(file.data(), file.size() - 5), false).ok());
    CHECK_FALSE(oe::codec::image::read_exr(oe::ByteView(file.data(), 20), false).ok());
    CHECK_FALSE(oe::codec::image::exr_size(oe::ByteView(file.data(), 20)).ok());
    CHECK_FALSE(oe::codec::image::is_exr(oe::ByteView(file.data(), 3)));
    CHECK_FALSE(oe::codec::image::read_exr(Bytes(64, 7), false).ok());
}
