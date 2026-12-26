#include "oe/assets/openings.hpp"

#include <doctest/doctest.h>

#include <memory>

namespace {
using namespace oe;

assets::CpuTexture make_facade(std::uint8_t window_alpha) {
    model::Image img;
    img.width = 64;
    img.height = 64;
    img.rgba.resize(std::size_t{64} * 64 * 4);
    for (std::uint32_t y = 0; y < 64; ++y) {
        for (std::uint32_t x = 0; x < 64; ++x) {
            const bool inside = x >= 24 && x < 40 && y >= 24 && y < 40;
            std::uint8_t* p = &img.rgba[(std::size_t{y} * 64 + x) * 4];
            if (inside) {
                p[0] = 20;
                p[1] = 25;
                p[2] = 30;
                p[3] = window_alpha;
            } else {
                p[0] = 200;
                p[1] = 200;
                p[2] = 200;
                p[3] = 255;
            }
        }
    }
    assets::CpuTexture tex;
    tex.image = std::move(img);
    return tex;
}

TEST_CASE("OpeningFinder finds opaque dark glass and ignores transparent cutouts") {
    assets::OpeningFinder finder;
    const auto opaque = make_facade(255);
    const auto cutout = make_facade(0);
    CHECK(finder.windows(opaque).size() == 1);
    CHECK(finder.windows(cutout).empty());
}

} // namespace
