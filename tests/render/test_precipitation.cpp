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
    s.detailed_rain = false; // the simple look; the detailed one has its own test
    return s;
}

// A frame from a fresh state: what the first frame of a run, or a screenshot, shows.
PrecipFrame build(const PrecipitationSettings& s, const PrecipitationInput& in, const FrameParams& f) {
    PrecipState state;
    return build_precip_frame(s, in, f, state);
}

constexpr float kCell = kPrecipCellMetres * kUnitsPerMetre;
// Particles a cell holds for a budget: `max_particles` is a density (65536 = one a cubic metre).
constexpr float kPerCell = kPrecipCellMetres * kPrecipCellMetres * kPrecipHeightMetres / kPrecipVolumeUnit;

} // namespace

TEST_CASE("precip: nothing falls, nothing is drawn") {
    const PrecipFrame none = build(settings(), PrecipitationInput{}, camera());
    CHECK_FALSE(none.active());
    CHECK(none.rain_instances == 0);
    CHECK(none.snow_instances == 0);
    CHECK(none.splash_instances == 0);

    PrecipitationInput rain;
    rain.rain = 0.003f; // below the least intensity
    CHECK_FALSE(build(settings(), rain, camera()).active());
}

TEST_CASE("precip: the setting off or a zero budget draws nothing") {
    PrecipitationInput in;
    in.rain = 1;
    PrecipitationSettings off = settings();
    off.on = false;
    CHECK_FALSE(build(off, in, camera()).active());
    PrecipitationSettings no_density = settings();
    no_density.density = 0;
    CHECK_FALSE(build(no_density, in, camera()).active());
    PrecipitationSettings none = settings(0);
    CHECK_FALSE(build(none, in, camera()).active());
}

TEST_CASE("precip: counts follow intensity, density and the budget") {
    PrecipitationInput in;
    in.rain = 0.5f;
    in.snow = 0.25f;
    PrecipFrame f = build(settings(10000), in, camera());
    // `max_particles` is a density: a cell holds its volume's share (rain a quarter of snow's).
    CHECK(f.rain_count == doctest::Approx(5000.0f));
    CHECK(f.rain_per_cell == doctest::Approx(5000.0f * kPerCell * kRainVolumeShare));
    CHECK(f.snow_count == doctest::Approx(2500.0f));
    CHECK(f.snow_per_cell == doctest::Approx(2500.0f * kPerCell));
    // The instances are the visible cells' particles, never more than the whole grid has.
    CHECK(f.rain_instances > 0);
    CHECK(f.rain_instances <= kPrecipMaxCells * static_cast<std::uint32_t>(std::ceil(f.rain_per_cell)));
    CHECK(f.snow_instances < f.rain_instances);

    PrecipitationSettings half = settings(10000);
    half.density = 0.5f;
    const PrecipFrame h = build(half, in, camera());
    CHECK(h.rain_per_cell == doctest::Approx(f.rain_per_cell * 0.5f));
    CHECK(h.snow_per_cell == doctest::Approx(f.snow_per_cell * 0.5f));

    in.rain = 0.00015f; // too small: no rain at all
    in.snow = 0;
    CHECK_FALSE(build(settings(10000), in, camera()).active());
    // A fraction of a particle per cell is one instance that shows dimly (it fades with the count).
    in.rain = 0.02f;
    f = build(settings(1000), in, camera());
    CHECK(f.rain_count == doctest::Approx(20.0f));
    CHECK(f.rain_per_cell < 1.0f);
    CHECK(f.rain_instances == f.rain_cell_count); // one slot a cell
}

TEST_CASE("precip: only cells that can be seen are drawn, and the far ones are thinned") {
    PrecipitationInput in;
    in.rain = 1;
    in.snow = 1;
    in.focus = {0, 0, 0};
    const PrecipFrame f = build(settings(20000), in, camera());
    REQUIRE(f.rain_cell_count > 0);
    CHECK(f.rain_cell_count < kPrecipMaxCells); // the corners are in the fade, the back is behind the camera
    CHECK(f.snow_cell_count == f.rain_cell_count);

    // The cells' first instances run on without gaps, and the instances are all there is.
    std::uint32_t next = 0;
    for (std::uint32_t i = 0; i < f.rain_cell_count; ++i) {
        CHECK(f.rain_cells[i].first == static_cast<float>(next));
        CHECK(f.rain_cells[i].count > 0);
        CHECK(f.rain_cells[i].count <= f.rain_per_cell + 1e-3f);
        next += static_cast<std::uint32_t>(std::ceil(f.rain_cells[i].count));
    }
    CHECK(next == f.rain_instances);

    // Farther from the eye: fewer particles, never fewer than the least share.
    const Vec3 eye = camera().eye;
    float nearest = 1e30f, farthest = 0;
    float nearest_count = 0, farthest_count = 0;
    for (std::uint32_t i = 0; i < f.rain_cell_count; ++i) {
        const PrecipCell& c = f.rain_cells[i];
        const Vec3 middle{(c.x + 0.5f) * f.cell_size, (c.y + 0.5f) * f.cell_size,
                          f.box_bottom + 0.5f * f.box_height};
        const float d = length(middle - eye);
        CHECK(c.count >= f.rain_per_cell * f.thin_least - 1e-3f);
        if (d < nearest) {
            nearest = d;
            nearest_count = c.count;
        }
        if (d > farthest) {
            farthest = d;
            farthest_count = c.count;
        }
    }
    CHECK(nearest_count >= farthest_count);

    // Looking away from everything: nothing to draw.
    FrameParams away = camera();
    away.view = look_at(away.eye, {0, -40000, 3000}, {0, 0, 1});
    const PrecipFrame none = build(settings(20000), in, away);
    CHECK(none.rain_cell_count == 0);
    CHECK(none.rain_instances == 0);
    // The far bands still draw rain over the view...
    CHECK(none.active());
    CHECK(none.far_layers > 0);
    CHECK(none.rain_level > 0);
    // ...and without them there is nothing to draw.
    PrecipitationSettings no_far = settings(20000);
    no_far.far_layers = 0;
    CHECK_FALSE(build(no_far, in, away).active());

    // Looking straight down at the focus sees every cell inside the fade.
    FrameParams down;
    down.eye = {0, 0, 4000};
    down.view = look_at(down.eye, {0, 0, 0}, {0, 1, 0});
    down.projection = perspective_reverse_z(1.6f, 1.0f, 10.0f);
    const PrecipFrame above = build(settings(20000), in, down);
    CHECK(above.rain_cell_count > 20);
}

TEST_CASE("precip: splashes follow the rain and their setting") {
    PrecipitationInput in;
    in.rain = 1;
    PrecipFrame f = build(settings(10000), in, camera());
    // A fixed world grid of slots; the rain decides how many of them show a splash.
    CHECK(f.splash_instances == kSplashCellsPerSide * kSplashCellsPerSide * kSplashSlots);
    CHECK(f.splash_chance == doctest::Approx(kSplashChance));
    CHECK(f.splash_cell > 0);
    in.rain = 0.5f;
    CHECK(build(settings(10000), in, camera()).splash_chance == doctest::Approx(kSplashChance * 0.5f));
    in.rain = 1;

    PrecipitationSettings no = settings(10000);
    no.splashes = false;
    CHECK(build(no, in, camera()).splash_instances == 0);

    // Snow has no splashes.
    in.rain = 0;
    in.snow = 1;
    CHECK(build(settings(10000), in, camera()).splash_instances == 0);
}

TEST_CASE("precip: wind slants the rain and carries the snow") {
    PrecipitationInput in;
    in.rain = 1;
    in.snow = 1;
    PrecipFrame calm = build(settings(), in, camera());
    CHECK(calm.rain_velocity.x == 0);
    CHECK(calm.rain_velocity.y == 0);
    CHECK(calm.rain_velocity.z < 0);
    CHECK(calm.snow_velocity.z < 0);
    CHECK(std::fabs(calm.rain_velocity.z) > std::fabs(calm.snow_velocity.z)); // rain falls faster

    in.wind_x = 5;
    PrecipFrame breeze = build(settings(), in, camera());
    CHECK(breeze.rain_velocity.x > 0);
    CHECK(breeze.rain_velocity.y == doctest::Approx(0.0f));
    CHECK(breeze.snow_velocity.x > breeze.rain_velocity.x * 0.5f); // snow follows the wind closely

    // A gale: the rain's angle is capped, so streaks never go flat.
    in.wind_x = 40;
    in.wind_y = 30;
    PrecipFrame gale = build(settings(), in, camera());
    const float across = std::sqrt(gale.rain_velocity.x * gale.rain_velocity.x +
                                   gale.rain_velocity.y * gale.rain_velocity.y);
    CHECK(across <= std::fabs(gale.rain_velocity.z) * kMaxRainSlant * 1.001f);
    CHECK(gale.rain_velocity.x / gale.rain_velocity.y == doctest::Approx(40.0f / 30.0f)); // direction kept
    const float drift = std::sqrt(gale.snow_velocity.x * gale.snow_velocity.x +
                                  gale.snow_velocity.y * gale.snow_velocity.y);
    CHECK(drift <= kMaxSnowDrift * kUnitsPerMetre * 1.001f);
}

TEST_CASE("precip: the grid follows the focus and only the focus") {
    PrecipitationInput in;
    in.rain = 1;
    in.focus = {1000, 2000, 50};
    PrecipFrame f = build(settings(), in, camera({1000, 1000, 800}));
    CHECK(f.cell_size == doctest::Approx(kCell));
    // The focus lies in the grid's middle cell.
    const std::int32_t cx = static_cast<std::int32_t>(std::floor(1000 / kCell));
    const std::int32_t cy = static_cast<std::int32_t>(std::floor(2000 / kCell));
    CHECK(f.grid_x == cx - kPrecipCellRadius);
    CHECK(f.grid_y == cy - kPrecipCellRadius);
    CHECK(f.box_bottom < 50); // reaches below the ground
    CHECK(f.box_bottom + f.box_height > 50);
    CHECK(f.fade_end == doctest::Approx(kPrecipCellRadius * kCell));
    CHECK(f.fade_start < f.fade_end);

    // The camera is not an input: another eye, another view, the same particles in the same places.
    const PrecipFrame far_frame = build(settings(), in, camera({1000, -9000, 6000}));
    CHECK(far_frame.grid_x == f.grid_x);
    CHECK(far_frame.grid_y == f.grid_y);
    CHECK(far_frame.cell_size == f.cell_size);
    CHECK(far_frame.box_bottom == f.box_bottom);
    CHECK(far_frame.box_height == f.box_height);
    CHECK(far_frame.fade_end == f.fade_end);
    CHECK(far_frame.rain_phase == f.rain_phase);
    CHECK(far_frame.rain_per_cell == f.rain_per_cell);

    // Moving the focus within a cell changes nothing about the grid; across a cell, one step.
    in.focus = {1000 + 10, 2000 + 10, 50};
    CHECK(build(settings(), in, camera()).grid_x == f.grid_x);
    in.focus = {1000 + kCell, 2000, 50};
    CHECK(build(settings(), in, camera()).grid_x == f.grid_x + 1);
}

TEST_CASE("precip: the displacement stays small however long the run") {
    PrecipitationInput in;
    in.rain = 1;
    in.snow = 1;
    in.wind_x = 8;
    in.time = 3.0e6; // a month
    const PrecipFrame f = build(settings(), in, camera());
    CHECK(std::fabs(f.rain_phase.x) < f.cell_size);
    CHECK(std::fabs(f.rain_phase.y) < f.cell_size);
    CHECK(std::fabs(f.rain_phase.z) < f.box_height);
    CHECK(std::fabs(f.snow_phase.z) < f.box_height);
    CHECK(f.time >= 0);
    CHECK(f.time < 600.0f);
}

TEST_CASE("precip: time and wind move the particles, the camera does not") {
    PrecipitationInput in;
    in.rain = 1;
    in.wind_x = 8;
    PrecipState state;
    in.time = 10;
    const PrecipFrame a = build_precip_frame(settings(), in, camera(), state);
    in.time = 11;
    const PrecipFrame b = build_precip_frame(settings(), in, camera(), state);
    float dz = b.rain_phase.z - a.rain_phase.z; // falling: velocity.z < 0
    if (dz > 0) {
        dz -= a.box_height;
    }
    CHECK(dz == doctest::Approx(a.rain_velocity.z).epsilon(0.01));
    float dx = b.rain_phase.x - a.rain_phase.x;
    if (dx < 0) {
        dx += a.cell_size;
    }
    CHECK(dx == doctest::Approx(a.rain_velocity.x).epsilon(0.01));

    // The same time seen from elsewhere: nothing moved.
    in.time = 11;
    const PrecipFrame c = build_precip_frame(settings(), in, camera({5000, 5000, 900}), state);
    CHECK(c.rain_phase == b.rain_phase);
    CHECK(c.snow_phase == b.snow_phase);

    // A clock that runs back adds nothing.
    in.time = 5;
    const PrecipFrame back = build_precip_frame(settings(), in, camera(), state);
    CHECK(back.rain_phase == b.rain_phase);

    // A wind that changes bends the motion: the displacement adds up, it does not jump.
    PrecipState gust;
    in.wind_x = 0;
    in.time = 100;
    const PrecipFrame calm = build_precip_frame(settings(), in, camera(), gust);
    in.wind_x = 20;
    in.time = 100.1;
    const PrecipFrame blown = build_precip_frame(settings(), in, camera(), gust);
    float moved = blown.rain_phase.x - calm.rain_phase.x;
    if (moved < 0) {
        moved += blown.cell_size;
    }
    CHECK(moved == doctest::Approx(blown.rain_velocity.x * 0.1f).epsilon(0.02));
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
    PrecipFrame day = build(settings(), in, frame);
    CHECK(day.light_count == 1); // only the fire in reach

    in.lamp_strength = 1;
    PrecipFrame night = build(settings(), in, frame);
    CHECK(night.light_count == kPrecipLights);
    // Nearest first: the fire at 100,100 is closest to the focus, then the lamps in order.
    CHECK(night.lights[0].position[0] == doctest::Approx(100.0f));
    for (std::uint32_t i = 2; i < night.light_count; ++i) {
        CHECK(night.lights[i].position[0] > night.lights[i - 1].position[0]);
    }
    CHECK(night.lights[1].position[0] == doctest::Approx(300.0f));
    // The lamps' colour is scaled by how much of them shows.
    in.lamp_strength = 0.5f;
    const PrecipFrame dusk = build(settings(), in, frame);
    CHECK(dusk.lights[1].color[0] == doctest::Approx(1.0f));
}

TEST_CASE("precip: the sun and sky of the frame are taken") {
    FrameParams frame = camera();
    frame.lights[0].direction = {0, 0, -1};
    frame.lights[0].color = {0.2f, 0.3f, 0.4f};
    frame.sky_ambient = {0.01f, 0.02f, 0.03f};
    PrecipitationInput in;
    in.snow = 0.5f;
    const PrecipFrame f = build(settings(), in, frame);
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
    PrecipFrame f = build(settings(), in, camera());
    CHECK(f.rain_instances == 0);
    CHECK(f.snow_instances > 0);
    CHECK(std::isfinite(f.snow_velocity.x));
    CHECK(std::isfinite(f.snow_phase.z));
    CHECK(std::isfinite(f.time));
    CHECK(f.light_count == 0);

    in.rain = 5; // above the range: clamped
    in.snow = -3;
    f = build(settings(10000), in, camera());
    CHECK(f.rain_count <= 10000.0f);
    CHECK(f.snow_instances == 0);
}

TEST_CASE("precip: an orthographic view has a constant pixel and no splashes") {
    FrameParams frame = camera();
    frame.projection = Mat4{};
    frame.projection.m[0] = {0.01f, 0, 0, 0};
    frame.projection.m[1] = {0, 0.02f, 0, 0};
    frame.projection.m[2] = {0, 0, 0.0001f, 1}; // depth: 10000 units in front of the eye
    frame.projection.m[3] = {0, 0, 0, 1};
    PrecipitationInput in;
    in.rain = 1;
    in.screen_height = 1000;
    const PrecipFrame f = build(settings(), in, frame);
    CHECK(f.orthographic);
    CHECK(f.pixel_per_depth == 0);
    CHECK(f.pixel_constant == doctest::Approx(2.0f * 50.0f / 1000.0f));
    CHECK(f.splash_instances == 0);
    CHECK(f.rain_instances > 0);

    const PrecipFrame persp = build(settings(), in, camera());
    CHECK_FALSE(persp.orthographic);
    CHECK(persp.pixel_per_depth > 0);
    CHECK(persp.pixel_constant == 0);
}

TEST_CASE("precip: heavy snow puts thousands of flakes in view, a third of them at Low") {
    // A low camera 12 m from the focus (the viewer's `--camera 0,0,0,0,20,1200`): looking along +y.
    const float m = kUnitsPerMetre;
    FrameParams low;
    low.eye = {0, -12 * m, 2 * m};
    low.view = look_at(low.eye, {0, 0, 0}, {0, 0, 1});
    low.projection = perspective_reverse_z(0.8f, 16.0f / 9.0f, 10.0f);
    PrecipitationInput in;
    in.snow = 1;
    in.focus = {0, 0, 0};
    in.screen_height = 720;

    PrecipitationSettings ultra = settings(65536);
    const PrecipFrame u = build(ultra, in, low);
    // A cubic metre holds one flake at snow 1 on Ultra: 1536 in a cell.
    CHECK(u.snow_per_cell == doctest::Approx(1536.0f));
    CHECK(u.snow_instances > 3000);
    CHECK(u.snow_instances < 20000); // culled and thinned, never the whole grid

    PrecipitationSettings lows = settings(24576);
    lows.density = 0.9f;
    const PrecipFrame l = build(lows, in, low);
    const float ratio = static_cast<float>(l.snow_instances) / static_cast<float>(u.snow_instances);
    CHECK(ratio > 0.25f);
    CHECK(ratio < 0.45f);

    // Snow 0.3 is light: under a third of the heavy snow's flakes.
    in.snow = 0.3f;
    CHECK(build(ultra, in, low).snow_instances < u.snow_instances / 2);

    // The near fade: gone within 1.5 m, there from 3 m.
    const PrecipFrame defaults;
    CHECK(defaults.near_start == doctest::Approx(1.5f * m));
    CHECK(defaults.near_end == doctest::Approx(3.0f * m));
    // Snow thins with the square of the distance, rain with the distance.
    CHECK(defaults.snow_thin_near < defaults.thin_near);
    CHECK(defaults.snow_thin_least < defaults.thin_least);
}

TEST_CASE("precip: detailed rain has more and finer drops and leaves snow alone") {
    PrecipitationInput in;
    in.rain = 1;
    in.snow = 1;
    PrecipitationSettings simple = settings(49152), detailed = simple;
    detailed.detailed_rain = true;
    const PrecipFrame a = build(simple, in, camera()), b = build(detailed, in, camera());
    CHECK_FALSE(a.detailed);
    REQUIRE(b.detailed);
    CHECK(b.rain_per_cell > 3 * a.rain_per_cell);
    CHECK(b.rain_width < a.rain_width);
    CHECK(b.splash_instances > 5 * a.splash_instances);
    CHECK(b.splash_instances == b.splash_side * b.splash_side * kDetailedSplashSlots);
    CHECK(b.snow_instances == a.snow_instances);
    CHECK(b.snow_per_cell == a.snow_per_cell);
    // The clock wraps after 600 s: a whole number of splash lives, so none jumps.
    const float lives = 600.0f / b.splash_seconds;
    CHECK(lives == doctest::Approx(std::round(lives)));
    // Rain that is too light to see is not made detailed either, and neither is an editor's axis view.
    in.rain = 0;
    CHECK_FALSE(build(detailed, in, camera()).detailed);

    // The far pass takes the near bands over only when the eye is outside the near particles' box.
    in.rain = 1;
    CHECK(build(detailed, in, camera({0, -1000, 800})).near_bands == 0);
    CHECK(build(detailed, in, camera({0, -5000, 5000})).near_bands == doctest::Approx(1.0f));

    // Low and Medium keep the simple rain.
    CHECK_FALSE(GraphicsSettings::for_tier(GraphicsTier::Low).precipitation.detailed_rain);
    CHECK_FALSE(GraphicsSettings::for_tier(GraphicsTier::Medium).precipitation.detailed_rain);
    CHECK(GraphicsSettings::for_tier(GraphicsTier::High).precipitation.detailed_rain);
    CHECK(GraphicsSettings::for_tier(GraphicsTier::Ultra).precipitation.detailed_rain);
}
