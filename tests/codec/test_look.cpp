#include "oe/codec/native/look.hpp"

#include <doctest/doctest.h>

using namespace oe;
using model::LookParam;

namespace {
const model::LookTrack& track(const model::Look& look, LookParam p) {
    return look.base[static_cast<std::size_t>(p)];
}
} // namespace

TEST_CASE("look: the built-in file reads without a warning") {
    const auto file = codec::native::read_look(codec::native::built_in_look_text());
    REQUIRE(file);
    CHECK(file->warnings.empty());
    CHECK(file->style == codec::native::LookStyle::Photographic);
    CHECK_FALSE(file->look.empty());
}

TEST_CASE("look: values, colours, times and weather are read") {
    const auto file = codec::native::read_look(R"(
version = 1
[exposure]
bias = 0.5
[light]
sun_color = "#ff8000"
[tone]
curve = "filmic"
[[time]]
at = "18:00"
grade = { temperature = 0.5, lut = "OpenEmery/dusk.png" }
[[time]]
at = "06:00"
grade = { temperature = -0.5 }
[rain]
grade = { saturation = 0.5 }
)");
    REQUIRE(file);
    CHECK(file->warnings.empty());
    CHECK(track(file->look, LookParam::Exposure).keys[0].value[0] == doctest::Approx(0.5f));
    CHECK(track(file->look, LookParam::SunColor).keys[0].value[1] == doctest::Approx(128.0f / 255.0f));
    CHECK(track(file->look, LookParam::Curve).keys[0].value[0] == 3.0f);
    const auto& temperature = track(file->look, LookParam::Temperature).keys;
    REQUIRE(temperature.size() == 2);
    CHECK(temperature[0].seconds == 6 * 3600.0);
    REQUIRE(file->look.luts.size() == 1);
    CHECK(file->look.luts[0].path == "OpenEmery/dusk.png");
    CHECK(file->look.weather[0][static_cast<std::size_t>(LookParam::Saturation)]);
}

TEST_CASE("look: mistakes are warnings and do not stop the file") {
    const auto file = codec::native::read_look(R"(
[exposure]
bias = 100.0
nonsense = 1
[grade]
contrast = "much"
saturation = 1.2
[bogus]
x = 1
)");
    REQUIRE(file);
    CHECK(file->warnings.size() == 4);
    CHECK(track(file->look, LookParam::Exposure).keys[0].value[0] == 6.0f);
    CHECK(track(file->look, LookParam::Contrast).keys.empty());
    CHECK_FALSE(track(file->look, LookParam::Saturation).keys.empty());
    CHECK_FALSE(codec::native::read_look("version = 2"));
    CHECK_FALSE(codec::native::read_look("= nonsense"));
}

TEST_CASE("look: a layer replaces only what it sets, and what is saved reads back") {
    auto low = codec::native::read_look("[grade]\nsaturation = 0.5\ncontrast = 1.5\n");
    auto high = codec::native::read_look("[grade]\ncontrast = 2.0\n");
    REQUIRE(low);
    REQUIRE(high);
    model::Look look;
    codec::native::apply_look_layer(low->look, look);
    codec::native::apply_look_layer(high->look, look);
    CHECK(track(look, LookParam::Saturation).keys[0].value[0] == 0.5f);
    CHECK(track(look, LookParam::Contrast).keys[0].value[0] == 2.0f);

    model::LookValues values;
    values.at(LookParam::Temperature) = {0.25f, 0.25f, 0.25f};
    values.at(LookParam::Lift) = {0.1f, 0.0f, -0.1f};
    values.at(LookParam::Curve) = {2, 2, 2};
    const auto back = codec::native::read_look(codec::native::write_look(values, "a.png"));
    REQUIRE(back);
    CHECK(back->warnings.empty());
    CHECK(track(back->look, LookParam::Temperature).keys[0].value[0] == doctest::Approx(0.25f));
    CHECK(track(back->look, LookParam::Lift).keys[0].value[2] == doctest::Approx(-0.1f));
    CHECK(track(back->look, LookParam::Curve).keys[0].value[0] == 2.0f);
    CHECK(back->look.luts.size() == 1);
}
