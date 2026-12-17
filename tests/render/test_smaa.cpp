#include "oe/render/frame.hpp"
#include "oe/render/graphics_settings.hpp"
#include "oe/render/smaa.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <span>

using namespace oe::render;

namespace {

std::uint64_t fnv1a(std::span<const std::uint8_t> bytes) {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (const std::uint8_t b : bytes) {
        hash = (hash ^ b) * 0x100000001b3ull;
    }
    return hash;
}

} // namespace

TEST_CASE("smaa quality is parsed and printed by the names the viewer takes") {
    for (const SmaaQuality q : {SmaaQuality::Off, SmaaQuality::Low, SmaaQuality::High}) {
        CHECK(parse_smaa_quality(to_string(q)) == q);
    }
    CHECK_FALSE(parse_smaa_quality("medium").has_value());
    CHECK_FALSE(parse_smaa_quality("").has_value());
    CHECK_FALSE(parse_smaa_quality("High").has_value());
}

TEST_CASE("smaa presets: off draws nothing, low is the reference's medium, high its high") {
    CHECK_FALSE(smaa_params(SmaaQuality::Off).enabled);

    const SmaaParams low = smaa_params(SmaaQuality::Low);
    CHECK(low.enabled);
    CHECK(low.threshold == doctest::Approx(0.1f));
    CHECK(low.max_search_steps == 8u);
    CHECK(low.max_search_steps_diag == 0u); // no diagonals
    CHECK(low.corner_rounding == doctest::Approx(100.0f)); // corners untouched

    const SmaaParams high = smaa_params(SmaaQuality::High);
    CHECK(high.enabled);
    CHECK(high.threshold == doctest::Approx(0.1f));
    CHECK(high.max_search_steps == 16u);
    CHECK(high.max_search_steps_diag == 8u);
    CHECK(high.corner_rounding == doctest::Approx(25.0f));
}

TEST_CASE("smaa: high looks further than low, and a frame draws without it by default") {
    const SmaaParams low = smaa_params(SmaaQuality::Low);
    const SmaaParams high = smaa_params(SmaaQuality::High);
    CHECK(high.max_search_steps > low.max_search_steps);
    CHECK(high.max_search_steps_diag > low.max_search_steps_diag);
    CHECK(high.corner_rounding < low.corner_rounding);
    CHECK_FALSE(FrameParams{}.smaa.enabled);
    // The search of the shaders is limited by what the area texture can hold (16 pixels, 20 diagonal).
    CHECK(high.max_search_steps * 2 <= 32u);
    CHECK(high.max_search_steps_diag <= 20u);
}

TEST_CASE("graphics settings keep SMAA's names") {
    const GraphicsSettings g;
    CHECK(g.anti_aliasing.smaa == AntiAliasingSettings::Smaa::High);
    CHECK(AntiAliasingSettings::Smaa::Low == SmaaQuality::Low);
    CHECK(AntiAliasingSettings::Smaa::Off == SmaaQuality::Off);
}

TEST_CASE("smaa lookup textures have the reference's sizes and bytes") {
    const auto area = smaa_area_texture();
    const auto search = smaa_search_texture();
    CHECK(area.size() == std::size_t{kSmaaAreaWidth} * kSmaaAreaHeight * 2);
    CHECK(area.size() == 179200u);
    CHECK(search.size() == std::size_t{kSmaaSearchWidth} * kSmaaSearchHeight);
    CHECK(search.size() == 1024u);
    // Checksums of tools/gen_smaa_tables.py's output of the reference's AreaTex.h and SearchTex.h
    // (https://github.com/iryoku/smaa, commit 71c806a8): any change of the tables shows here.
    CHECK(fnv1a(area) == 0x247a58bbba65292dull);
    CHECK(fnv1a(search) == 0x21c1fcf0aa631065ull);
    // The search texture starts with the pattern the shaders' lookup relies on.
    CHECK(search[0] == 0xfe);
    CHECK(search[1] == 0xfe);
    CHECK(search[2] == 0x00);
    CHECK(search[3] == 0x7f);
    // The area texture is empty in its first texels (no edges, no area) and not empty overall.
    for (std::size_t i = 0; i < 16; ++i) {
        CHECK(area[i] == 0);
    }
    std::uint64_t sum = 0;
    for (const std::uint8_t b : area) {
        sum += b;
    }
    CHECK(sum == 5292436u);
}
