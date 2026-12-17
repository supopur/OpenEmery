// The ground weather's noise and ripple textures (oe/render/weather_textures.hpp).
#include "oe/render/weather_textures.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

using namespace oe::render;

TEST_CASE("weather noise: size, mean near a half, opaque range, deterministic") {
    const auto a = make_weather_noise();
    REQUIRE(a.size() == std::size_t{kWeatherNoiseSize} * kWeatherNoiseSize * 4);
    CHECK(a == make_weather_noise());
    for (int c = 0; c < 4; ++c) {
        double sum = 0;
        int lo = 255, hi = 0;
        for (std::size_t i = static_cast<std::size_t>(c); i < a.size(); i += 4) {
            sum += a[i];
            lo = std::min<int>(lo, a[i]);
            hi = std::max<int>(hi, a[i]);
        }
        const double mean = sum / (static_cast<double>(a.size()) / 4.0) / 255.0;
        CHECK(mean > 0.4);
        CHECK(mean < 0.6);
        CHECK(hi - lo > 100); // it varies, it is not a flat grey
    }
}

TEST_CASE("weather noise: tiles, the texel after the last is the first one's neighbour in the pattern") {
    // A tiling texture changes by a small step across its wrap edge, like anywhere else in it.
    const auto a = make_weather_noise();
    const std::size_t n = kWeatherNoiseSize;
    int worst_wrap = 0, worst_inside = 0;
    for (std::size_t y = 0; y < n; ++y) {
        for (int c = 0; c < 4; ++c) {
            const int first = a[(y * n + 0) * 4 + c];
            const int last = a[(y * n + n - 1) * 4 + c];
            worst_wrap = std::max(worst_wrap, std::abs(first - last));
            for (std::size_t x = 0; x + 1 < n; ++x) {
                worst_inside = std::max(worst_inside, std::abs(int{a[(y * n + x) * 4 + c]} - int{a[(y * n + x + 1) * 4 + c]}));
            }
        }
    }
    CHECK(worst_wrap <= worst_inside + 8);
}

TEST_CASE("ripple flipbook: size, the rings stay inside their cell and the frame edges are quiet") {
    const auto a = make_ripple_flipbook();
    REQUIRE(a.size() == std::size_t{kRippleAtlasSize} * kRippleAtlasSize * 4);
    int moving = 0;
    int edge_loud = 0;
    for (std::uint32_t f = 0; f < kRippleFrames; ++f) {
        const std::uint32_t col = f % kRippleFramesPerSide, row = f / kRippleFramesPerSide;
        for (std::uint32_t y = 0; y < kRippleFrameSize; ++y) {
            for (std::uint32_t x = 0; x < kRippleFrameSize; ++x) {
                const std::size_t i = ((std::size_t{row} * kRippleFrameSize + y) * kRippleAtlasSize +
                                       col * kRippleFrameSize + x) * 4;
                const int sx = std::abs(int{a[i]} - 128), sy = std::abs(int{a[i + 1]} - 128);
                CHECK(a[i + 3] == 255);
                if (sx > 10 || sy > 10) {
                    ++moving;
                }
                const bool edge = x == 0 || y == 0 || x == kRippleFrameSize - 1 || y == kRippleFrameSize - 1;
                if (edge && (sx > 3 || sy > 3)) {
                    ++edge_loud;
                }
            }
        }
    }
    CHECK(moving > 1000); // there are rings
    CHECK(edge_loud == 0);
}
