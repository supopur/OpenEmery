#include "oe/render/frame.hpp"
#include "oe/render/graphics_settings.hpp"
#include "oe/render/ssr.hpp"

#include <doctest/doctest.h>

#include <type_traits>

using namespace oe::render;

TEST_CASE("ssr quality is parsed and printed by the names the viewer takes") {
    for (const SsrQuality q : {SsrQuality::Off, SsrQuality::Low, SsrQuality::Medium, SsrQuality::High}) {
        CHECK(parse_ssr_quality(to_string(q)) == q);
    }
    CHECK_FALSE(parse_ssr_quality("ultra").has_value());
    CHECK_FALSE(parse_ssr_quality("").has_value());
    CHECK_FALSE(parse_ssr_quality("High").has_value());
}

TEST_CASE("ssr: the settings' quality is the pass's quality") {
    static_assert(std::is_same_v<ReflectionSettings::Quality, SsrQuality>);
    CHECK(ReflectionSettings{}.quality == SsrQuality::Medium);
}

TEST_CASE("ssr: off draws nothing, a frame has it off by default") {
    CHECK_FALSE(ssr_params(SsrQuality::Off).enabled);
    CHECK_FALSE(FrameParams{}.ssr.enabled);
    CHECK_FALSE(FrameParams{}.ssr.depth_only);
    for (const SsrQuality q : {SsrQuality::Low, SsrQuality::Medium, SsrQuality::High}) {
        CHECK(ssr_params(q).enabled);
    }
}

TEST_CASE("ssr: each quality costs more than the one below it") {
    const SsrParams low = ssr_params(SsrQuality::Low), medium = ssr_params(SsrQuality::Medium),
                    high = ssr_params(SsrQuality::High);
    CHECK(low.divide >= medium.divide);
    CHECK(medium.divide >= high.divide);
    CHECK(low.max_steps < medium.max_steps);
    CHECK(medium.max_steps < high.max_steps);
    CHECK(low.max_distance < medium.max_distance);
    CHECK(medium.max_distance < high.max_distance);
    for (const SsrParams& p : {low, medium, high}) {
        CHECK(p.divide >= 1);
        CHECK(p.divide <= 4);
        CHECK(p.hiz_levels >= 1);
        CHECK(p.hiz_levels <= kSsrMaxHizLevels);
        CHECK(p.history >= 0.0f);
        CHECK(p.history <= 0.95f); // never all history: the buffer must follow the scene
    }
}

TEST_CASE("ssr: a setting with no surface left switches the pass off") {
    ReflectionSettings s;
    s.quality = SsrQuality::High;
    CHECK(ssr_params(s).enabled);
    CHECK(ssr_params(s).surfaces == kSsrAllSurfaces);
    s.wet_ground = s.water = s.glass = s.car_paint = false;
    CHECK(ssr_params(s).surfaces == 0u);
    CHECK_FALSE(ssr_params(s).enabled);
}

TEST_CASE("ssr: the surface flags map to their bits") {
    ReflectionSettings s;
    s.wet_ground = false;
    s.glass = false;
    CHECK(ssr_params(s).surfaces == (kSsrWater | kSsrCarPaint));
    s = {};
    s.water = false;
    s.car_paint = false;
    CHECK(ssr_params(s).surfaces == (kSsrWetGround | kSsrGlass));
}

TEST_CASE("ssr: the tiers' reflection settings give the planned cost") {
    CHECK_FALSE(ssr_params(GraphicsSettings::for_tier(GraphicsTier::Low).reflections).enabled);
    const SsrParams medium = ssr_params(GraphicsSettings::for_tier(GraphicsTier::Medium).reflections);
    CHECK(medium.enabled);
    CHECK((medium.surfaces & kSsrCarPaint) == 0u); // the Medium tier leaves car paint out
    CHECK(ssr_params(GraphicsSettings::for_tier(GraphicsTier::Ultra).reflections).max_steps >
          medium.max_steps);
}

TEST_CASE("ssr: sizes of the trace and the pyramid") {
    const SsrParams medium = ssr_params(SsrQuality::Medium);
    SsrSize size = ssr_size(medium, 1920, 1080);
    CHECK(size.width == 960u);
    CHECK(size.height == 540u);
    CHECK(size.levels == 5u);
    size = ssr_size(ssr_params(SsrQuality::Low), 1920, 1080);
    CHECK(size.width == 480u);
    CHECK(size.height == 270u);
    CHECK(size.levels == 4u);

    // Tiny frames never give a zero size or a level without texels.
    size = ssr_size(medium, 1, 1);
    CHECK(size.width == 1u);
    CHECK(size.height == 1u);
    CHECK(size.levels == 1u);
    size = ssr_size(medium, 6, 40);
    CHECK(size.width == 3u);
    CHECK(size.levels == 2u); // 3 -> 1: a third level would be empty
}

TEST_CASE("ssr: pyramid levels are halved and rounded up") {
    CHECK(ssr_level_size(960, 0) == 960u);
    CHECK(ssr_level_size(960, 1) == 480u);
    CHECK(ssr_level_size(540, 2) == 135u);
    CHECK(ssr_level_size(541, 1) == 271u);
    CHECK(ssr_level_size(541, 2) == 136u); // ceil(ceil(541 / 2) / 2)
    CHECK(ssr_level_size(1, 4) == 1u);
}
