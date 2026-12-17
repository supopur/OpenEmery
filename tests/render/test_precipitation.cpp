// Falling rain and snow (render/precipitation): counts, wind, the box, lights. Pure CPU.

#include "oe/render/precipitation.hpp"

#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <vector>

using namespace oe;
using namespace oe::render;

namespace {

FrameParams camera(Vec3 eye = {0, -4000, 3000}) {
    FrameParams f;
    f.eye = eye;
    f.view = look_at(eye, {0, 0, 0}, {0, 0, 1});
    f.projection = perspective_reverse_z(0.8f, 16.0f / 9.0f, 10.0f);
    return f;
}

PrecipitationSettings settings(std::uint32_t max = 10000) {
    PrecipitationSettings s;
    s.on = true;
    s.density = 1.0f;
    s.max_particles = max;
    s.splashes = true;
    return s;
}

} // namespace

TEST_CASE("precip: nothing falls, nothing is drawn") {
    const PrecipFrame none = build_precip_frame(settings(), PrecipitationInput{}, camera());
    CHECK_FALSE(none.active());
    CHECK(none.rain_instances == 0);
    CHECK(none.snow_instances == 0);
    CHECK(none.splash_instances == 0);

    PrecipitationInput rain;
    rain.rain = 0.003f; // below the least intensity
    CHECK_FALSE(build_precip_frame(settings(), rain, camera()).active());
}

TEST_CASE("precip: the setting off or a zero budget draws nothing") {
    PrecipitationInput in;
    in.rain = 1;
    PrecipitationSettings off = settings();
    off.on = false;
    CHECK_FALSE(build_precip_frame(off, in, camera()).active());
    PrecipitationSettings no_density = settings();
    no_density.density = 0;
    CHECK_FALSE(build_precip_frame(no_density, in, camera()).active());
    PrecipitationSettings none = settings(0);
    CHECK_FALSE(build_precip_frame(none, in, camera()).active());
}

TEST_CASE("precip: counts follow intensity, density and the budget") {
    PrecipitationInput in;
    in.rain = 0.5f;
    in.snow = 0.25f;
    PrecipFrame f = build_precip_frame(settings(10000), in, camera());
    CHECK(f.rain_count == doctest::Approx(5000.0f));
    CHECK(f.rain_instances == 5000);
    CHECK(f.snow_count == doctest::Approx(2500.0f));
    CHECK(f.snow_instances == 2500);

    PrecipitationSettings half = settings(10000);
    half.density = 0.5f;
    f = build_precip_frame(half, in, camera());
    CHECK(f.rain_instances == 2500);
    CHECK(f.snow_instances == 1250);

    in.rain = 0.00015f; // too small: no rain at all
    in.snow = 0;
    CHECK_FALSE(build_precip_frame(settings(10000), in, camera()).active());
    // A fractional count shows the last particle partly: instances are rounded up.
    in.rain = 0.0125f;
    f = build_precip_frame(settings(1000), in, camera());
    CHECK(f.rain_count == doctest::Approx(12.5f));
    CHECK(f.rain_instances == 13);
}

TEST_CASE("precip: splashes follow the rain and their setting") {
    PrecipitationInput in;
    in.rain = 1;
    PrecipFrame f = build_precip_frame(settings(10000), in, camera());
    CHECK(f.splash_instances > 0);
    CHECK(f.splash_count <= 2500.0f + 0.001f); // never more than a quarter of the budget
    CHECK(f.splash_count == doctest::Approx(10000.0f * kSplashShare));

    PrecipitationSettings no = settings(10000);
    no.splashes = false;
    CHECK(build_precip_frame(no, in, camera()).splash_instances == 0);

    // Snow has no splashes.
    in.rain = 0;
    in.snow = 1;
    CHECK(build_precip_frame(settings(10000), in, camera()).splash_instances == 0);
}

TEST_CASE("precip: wind slants the rain and carries the snow") {
    PrecipitationInput in;
    in.rain = 1;
    in.snow = 1;
    PrecipFrame calm = build_precip_frame(settings(), in, camera());
    CHECK(calm.rain_velocity.x == 0);
    CHECK(calm.rain_velocity.y == 0);
    CHECK(calm.rain_velocity.z < 0);
    CHECK(calm.snow_velocity.z < 0);
    CHECK(std::fabs(calm.rain_velocity.z) > std::fabs(calm.snow_velocity.z)); // rain falls faster

    in.wind_x = 5;
    PrecipFrame breeze = build_precip_frame(settings(), in, camera());
    CHECK(breeze.rain_velocity.x > 0);
    CHECK(breeze.rain_velocity.y == doctest::Approx(0.0f));
    CHECK(breeze.snow_velocity.x > breeze.rain_velocity.x * 0.5f); // snow follows the wind closely

    // A gale: the rain's angle is capped, so streaks never go flat.
    in.wind_x = 40;
    in.wind_y = 30;
    PrecipFrame gale = build_precip_frame(settings(), in, camera());
    const float across = std::sqrt(gale.rain_velocity.x * gale.rain_velocity.x +
                                   gale.rain_velocity.y * gale.rain_velocity.y);
    CHECK(across <= std::fabs(gale.rain_velocity.z) * kMaxRainSlant * 1.001f);
    CHECK(gale.rain_velocity.x / gale.rain_velocity.y == doctest::Approx(40.0f / 30.0f)); // direction kept
    const float drift = std::sqrt(gale.snow_velocity.x * gale.snow_velocity.x +
                                  gale.snow_velocity.y * gale.snow_velocity.y);
    CHECK(drift <= kMaxSnowDrift * kUnitsPerMetre * 1.001f);
}

TEST_CASE("precip: the box follows the focus and grows with the distance, in steps") {
    PrecipitationInput in;
    in.rain = 1;
    in.focus = {1000, 2000, 50};
    const FrameParams near_cam = camera({1000, 1000, 800});
    PrecipFrame f = build_precip_frame(settings(), in, near_cam);
    CHECK(f.focus.x == 1000);
    CHECK(f.box_origin.x == doctest::Approx(1000 - f.half_extent));
    CHECK(f.box_origin.y == doctest::Approx(2000 - f.half_extent));
    CHECK(f.box_size.x == doctest::Approx(2 * f.half_extent));
    CHECK(f.box_origin.z < 50); // reaches below the ground
    CHECK(f.box_origin.z + f.box_size.z > 50);

    const FrameParams far_cam = camera({1000, -9000, 6000});
    const PrecipFrame g = build_precip_frame(settings(), in, far_cam);
    CHECK(g.half_extent >= f.half_extent);
    CHECK(g.box_size.z >= f.box_size.z);
    // Sizes are whole steps of 4 m.
    CHECK(std::fmod(g.half_extent / (4 * kUnitsPerMetre) + 0.001f, 1.0f) < 0.01f);
}

TEST_CASE("precip: the lattice phase stays small however long the run") {
    PrecipitationInput in;
    in.rain = 1;
    in.snow = 1;
    in.wind_x = 8;
    in.time = 3.0e6; // a month
    const PrecipFrame f = build_precip_frame(settings(), in, camera());
    CHECK(std::fabs(f.rain_phase.x) < f.box_size.x);
    CHECK(std::fabs(f.rain_phase.z) < f.box_size.z);
    CHECK(std::fabs(f.snow_phase.z) < f.box_size.z);
    CHECK(f.time >= 0);
    CHECK(f.time < 600.0f);

    // Time moves the lattice by velocity * time (mod the box).
    PrecipitationInput a = in, b = in;
    a.time = 10;
    b.time = 11;
    const PrecipFrame fa = build_precip_frame(settings(), a, camera());
    const PrecipFrame fb = build_precip_frame(settings(), b, camera());
    float dz = fb.rain_phase.z - fa.rain_phase.z; // falling: velocity.z < 0
    if (dz > 0) {
        dz -= fa.box_size.z;
    }
    CHECK(dz == doctest::Approx(fa.rain_velocity.z).epsilon(0.01));
}

TEST_CASE("precip: the nearest lights glow in the drops") {
    FrameParams frame = camera();
    // The sun is lights[0]; two fires follow.
    frame.light_count = 3;
    frame.lights[1] = Light{Light::Type::Point, {100, 100, 80}, {0, 0, -1}, {4, 2, 1}, 900, 0};
    frame.lights[2] = Light{Light::Type::Point, {90000, 0, 80}, {0, 0, -1}, {4, 2, 1}, 900, 0}; // far away
    std::vector<LampGpu> lamps;
    for (int i = 0; i < 20; ++i) {
        LampGpu l;
        l.position[0] = static_cast<float>(i) * 200 + 300;
        l.position[1] = 0;
        l.position[2] = 400;
        l.range = 1000;
        l.color[0] = l.color[1] = l.color[2] = 2;
        lamps.push_back(l);
    }
    PrecipitationInput in;
    in.rain = 1;
    in.focus = {0, 0, 0};
    in.lamps = lamps;
    in.lamp_strength = 0; // by day the lamps do not glow
    PrecipFrame day = build_precip_frame(settings(), in, frame);
    CHECK(day.light_count == 1); // only the fire in reach

    in.lamp_strength = 1;
    PrecipFrame night = build_precip_frame(settings(), in, frame);
    CHECK(night.light_count == kPrecipLights);
    // Nearest first: the fire at 100,100 is closest to the focus, then the lamps in order.
    CHECK(night.lights[0].position[0] == doctest::Approx(100.0f));
    for (std::uint32_t i = 2; i < night.light_count; ++i) {
        CHECK(night.lights[i].position[0] > night.lights[i - 1].position[0]);
    }
    CHECK(night.lights[1].position[0] == doctest::Approx(300.0f));
    // The lamps' colour is scaled by how much of them shows.
    in.lamp_strength = 0.5f;
    const PrecipFrame dusk = build_precip_frame(settings(), in, frame);
    CHECK(dusk.lights[1].color[0] == doctest::Approx(1.0f));
}

TEST_CASE("precip: the sun and sky of the frame are taken") {
    FrameParams frame = camera();
    frame.lights[0].direction = {0, 0, -1};
    frame.lights[0].color = {0.2f, 0.3f, 0.4f};
    frame.sky_ambient = {0.01f, 0.02f, 0.03f};
    PrecipitationInput in;
    in.snow = 0.5f;
    const PrecipFrame f = build_precip_frame(settings(), in, frame);
    CHECK(f.sun_color.z == doctest::Approx(0.4f));
    CHECK(f.sun_direction.z == doctest::Approx(-1.0f));
    CHECK(f.ambient.y == doctest::Approx(0.02f));
}

TEST_CASE("precip: bad numbers never reach the shaders") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    PrecipitationInput in;
    in.rain = nan;
    in.snow = 0.5f;
    in.wind_x = nan;
    in.time = std::numeric_limits<double>::infinity();
    in.lamp_strength = nan;
    PrecipFrame f = build_precip_frame(settings(), in, camera());
    CHECK(f.rain_instances == 0);
    CHECK(f.snow_instances > 0);
    CHECK(std::isfinite(f.snow_velocity.x));
    CHECK(std::isfinite(f.snow_phase.z));
    CHECK(std::isfinite(f.time));
    CHECK(f.light_count == 0);

    in.rain = 5; // above the range: clamped
    in.snow = -3;
    f = build_precip_frame(settings(10000), in, camera());
    CHECK(f.rain_instances <= 10000);
    CHECK(f.snow_instances == 0);
}

TEST_CASE("precip: an orthographic view has a constant pixel and no splashes") {
    FrameParams frame = camera();
    frame.projection = Mat4{};
    frame.projection.m[0] = {0.01f, 0, 0, 0};
    frame.projection.m[1] = {0, 0.02f, 0, 0};
    frame.projection.m[2] = {0, 0, 0.001f, 1};
    frame.projection.m[3] = {0, 0, 0, 1};
    PrecipitationInput in;
    in.rain = 1;
    in.screen_height = 1000;
    const PrecipFrame f = build_precip_frame(settings(), in, frame);
    CHECK(f.orthographic);
    CHECK(f.pixel_per_depth == 0);
    CHECK(f.pixel_constant == doctest::Approx(2.0f * 50.0f / 1000.0f));
    CHECK(f.splash_instances == 0);
    CHECK(f.rain_instances > 0);

    const PrecipFrame persp = build_precip_frame(settings(), in, camera());
    CHECK_FALSE(persp.orthographic);
    CHECK(persp.pixel_per_depth > 0);
    CHECK(persp.pixel_constant == 0);
}
