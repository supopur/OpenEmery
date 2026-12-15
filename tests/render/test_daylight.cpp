#include "oe/render/daylight.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace oe;

namespace {

// Dark at night, bright towards the sun between 06:00 and 18:00, half as bright away from it.
model::Image gradient() {
    model::Image g{4, 24, {}};
    for (std::uint32_t y = 0; y < g.height; ++y) {
        for (std::uint32_t x = 0; x < g.width; ++x) {
            const bool day = y >= 6 && y < 18;
            const int v = day ? (x == g.width - 1 ? 200 : 100) : 20;
            const auto c = static_cast<std::uint8_t>(v);
            g.rgba.insert(g.rgba.end(), {c, c, c, 255});
        }
    }
    return g;
}

float linear(int display_times_two) {
    return std::pow(static_cast<float>(display_times_two) / 255.0f, 2.2f);
}

} // namespace

TEST_CASE("daylight: a surface is its texture times the gradient times two") {
    const auto noon = render::daylight_at(gradient(), 12 * 3600);
    CHECK(noon.front().x == doctest::Approx(linear(200)));
    CHECK(noon.back().x == doctest::Approx(linear(400)));
    const auto night = render::daylight_at(gradient(), 0);
    CHECK(night.back().x == doctest::Approx(linear(40)));
    // The clock wraps.
    CHECK(render::daylight_at(gradient(), 36 * 3600).back().x == doctest::Approx(noon.back().x));
    CHECK(render::daylight_at(gradient(), -12 * 3600).back().x == doctest::Approx(noon.back().x));
}

TEST_CASE("daylight: night is while the sunlit side is darker than half") {
    const model::DayCycle cycle = render::day_cycle(gradient());
    CHECK(cycle.night_to == doctest::Approx(6 * 3600).epsilon(0.1));
    CHECK(cycle.night_from == doctest::Approx(18 * 3600).epsilon(0.05));
    CHECK(cycle.is_night(0));
    CHECK(cycle.is_night(23 * 3600));
    CHECK_FALSE(cycle.is_night(12 * 3600));
}

TEST_CASE("daylight: the sky darkens with the night") {
    render::FrameParams noon, night;
    render::apply_daylight(noon, gradient(), 12 * 3600);
    render::apply_daylight(night, gradient(), 0);
    CHECK(noon.daylight_on);
    CHECK(noon.background.z == doctest::Approx(render::FrameParams{}.background.z));
    CHECK(night.background.z < noon.background.z * 0.1f);
    CHECK(night.lights[0].color.x < noon.lights[0].color.x);
}
