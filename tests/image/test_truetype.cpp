// TrueType -> bitmap font, with whichever of the system fonts the viewer uses is installed.
#include <doctest/doctest.h>

#include "oe/codec/image/truetype.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

using namespace oe;

TEST_CASE("truetype: a system font gives cells with the accented letters of Czech") {
    std::vector<std::uint8_t> ttf;
    for (const char* path : {"/System/Library/Fonts/Supplemental/Arial.ttf", "C:/Windows/Fonts/arial.ttf",
                             "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
                             "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"}) {
        if (std::ifstream in{std::filesystem::path(path), std::ios::binary}) {
            ttf.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            break;
        }
    }
    if (ttf.empty()) {
        return; // no such font here
    }
    const float a = codec::image::truetype_advance(ttf, 20, U'H');
    CHECK(a > 10);
    const auto font = codec::image::read_truetype(ttf, {40, 30, 20, 2});
    REQUIRE(font);
    for (const char32_t c : {U'H', U'\u010c', U'\u0161', U'\u016f', U'\u010f', U' '}) {
        const model::Glyph* g = font->find(c);
        REQUIRE(g);
        CHECK(g->height == 40);
        CHECK(g->width > 0);
    }
    REQUIRE(font->atlas);
    CHECK(font->atlas->valid());
    CHECK_FALSE(codec::image::read_truetype(std::vector<std::uint8_t>(64, 0), {}));
}
