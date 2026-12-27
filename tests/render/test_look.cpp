#include "oe/render/frame.hpp"
#include "oe/render/look.hpp"

#include <doctest/doctest.h>

using namespace oe;
using model::LookParam;

namespace {
model::Look with(LookParam p, std::vector<model::LookKey> keys) {
    model::Look look;
    look.base[static_cast<std::size_t>(p)].keys = std::move(keys);
    return look;
}
constexpr double kHour = 3600;
} // namespace

TEST_CASE("look: values change smoothly between times, over midnight too") {
    const auto look = with(LookParam::Temperature, {{6 * kHour, {0, 0, 0}}, {18 * kHour, {1, 1, 1}}});
    const auto at = [&](double hours) {
        return render::evaluate_look(look, {hours * kHour}).number(LookParam::Temperature);
    };
    CHECK(at(6) == doctest::Approx(0));
    CHECK(at(12) == doctest::Approx(0.5));
    CHECK(at(18) == doctest::Approx(1));
    CHECK(at(0) == doctest::Approx(0.5));
}

TEST_CASE("look: weather blends by its amount and the curve does not blend") {
    model::Look look = with(LookParam::Saturation, {{0, {1, 1, 1}}});
    look.weather[0][static_cast<std::size_t>(LookParam::Saturation)] = model::LookValue{0, 0, 0};
    look.weather[0][static_cast<std::size_t>(LookParam::Curve)] = model::LookValue{3, 3, 3};
    const auto half = render::evaluate_look(look, {12 * kHour, 0.25f});
    CHECK(half.number(LookParam::Saturation) == doctest::Approx(0.75f));
    CHECK(half.number(LookParam::Curve) == 0.0f);
    CHECK(render::evaluate_look(look, {12 * kHour, 0.75f}).number(LookParam::Curve) == 3.0f);
}

TEST_CASE("look: what scripts hold lies over the files by its weight") {
    const auto look = with(LookParam::Saturation, {{0, {1, 1, 1}}});
    const std::vector<model::LookOverride> held{{static_cast<std::uint16_t>(LookParam::Saturation),
                                                 {0, 0, 0}, {0, 0, 0}, 0, 1, 100.0, 10.0f}};
    render::LookMoment moment{12 * kHour};
    moment.overrides = held;
    moment.sim_time = 105.0;
    CHECK(render::evaluate_look(look, moment).number(LookParam::Saturation) == doctest::Approx(0.5f));
    moment.sim_time = 200.0;
    CHECK(render::evaluate_look(look, moment).number(LookParam::Saturation) == doctest::Approx(0.0f));
}

TEST_CASE("look: default values change nothing") {
    render::FrameParams frame;
    frame.daylight_on = true;
    frame.daylight.fill({0.2f, 0.3f, 0.4f});
    const auto before = frame.daylight;
    render::apply_look(model::LookValues{}, frame);
    CHECK_FALSE(frame.look.enabled);
    CHECK(frame.exposure == 1.0f);
    CHECK(frame.daylight[7].z == before[7].z);
}

TEST_CASE("look: sun and sky are tinted apart and exposure is in stops") {
    render::FrameParams frame;
    frame.daylight_on = true;
    frame.daylight.fill({0.2f, 0.2f, 0.2f});
    frame.daylight[render::kDaylightColumns - 1] = {1.0f, 1.0f, 1.0f};
    model::LookValues values;
    values.at(LookParam::SunStrength) = {2, 2, 2};
    values.at(LookParam::SkyStrength) = {0.5f, 0.5f, 0.5f};
    values.at(LookParam::Exposure) = {1, 1, 1};
    render::apply_look(values, frame);
    CHECK(frame.look.enabled);
    CHECK(frame.exposure == doctest::Approx(2.0f));
    CHECK(frame.daylight[2].x == doctest::Approx(0.1f));
    CHECK(frame.daylight[render::kDaylightColumns - 1].x == doctest::Approx(0.1f + 1.6f));
}

TEST_CASE("look: auto exposure brightens dim light within its limits") {
    render::FrameParams frame;
    frame.daylight_on = true;
    frame.daylight.fill({0.01f, 0.01f, 0.01f});
    model::LookValues values;
    values.at(LookParam::AutoExposure) = {1, 1, 1};
    CHECK(render::auto_exposure(values, frame) == doctest::Approx(1.5f));
    frame.daylight.fill({100, 100, 100});
    CHECK(render::auto_exposure(values, frame) == doctest::Approx(-1.0f));
}

TEST_CASE("look: natural light takes the colour cast out and keeps the brightness") {
    render::FrameParams frame;
    frame.daylight_on = true;
    frame.daylight.fill({0.6f, 0.2f, 0.2f}); // a red dusk
    model::LookValues values;
    values.at(LookParam::NaturalLight) = {1, 1, 1};
    render::apply_look(values, frame);
    const auto light = frame.daylight[3];
    CHECK(light.x == doctest::Approx(light.z));
    CHECK(light.y == doctest::Approx(0.2126f * 0.6f + 0.7874f * 0.2f));
}
