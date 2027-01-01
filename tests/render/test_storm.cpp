#include "oe/render/storm.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace oe;
using namespace oe::render;

namespace {

// Runs the schedule at 30 frames per second for `seconds`; returns every bolt it began.
std::vector<Strike> run(Lightning& l, float storm, double seconds, double from = 0) {
    std::vector<Strike> all;
    for (double t = from; t < from + seconds; t += 1.0 / 30.0) {
        l.update(t, storm, {1000, 2000, 0}, &all);
    }
    return all;
}

} // namespace

TEST_CASE("lightning: none below the threshold, more as the storm grows") {
    Lightning calm(7);
    CHECK(calm.rate_per_minute(0.0f) == 0.0f);
    CHECK(calm.rate_per_minute(calm.settings().threshold) == 0.0f);
    CHECK(run(calm, 0.19f, 600).empty());
    CHECK(calm.total() == 0);

    const float low = calm.rate_per_minute(0.3f), mid = calm.rate_per_minute(0.6f), high = calm.rate_per_minute(1.0f);
    CHECK(low > 0.0f);
    CHECK(low < mid);
    CHECK(mid < high);
    CHECK(high == doctest::Approx(calm.settings().rate_high));

    // Counted over an hour the bolts follow the rate (a Bernoulli roll per slot: a few percent of noise).
    Lightning light(7), heavy(7);
    const auto few = run(light, 0.3f, 3600), many = run(heavy, 1.0f, 3600);
    CHECK(few.size() < many.size());
    CHECK(static_cast<double>(many.size()) == doctest::Approx(14.0 * 60.0).epsilon(0.12));
    CHECK(static_cast<double>(few.size()) == doctest::Approx(60.0 * low).epsilon(0.25));
}

TEST_CASE("lightning: the same seed gives the same bolts, another seed other ones") {
    Lightning a(1234), b(1234), c(99);
    const auto first = run(a, 0.8f, 300), second = run(b, 0.8f, 300), other = run(c, 0.8f, 300);
    REQUIRE(first.size() > 10);
    REQUIRE(first.size() == second.size());
    for (std::size_t i = 0; i < first.size(); ++i) {
        CHECK(first[i].start == second[i].start);
        CHECK(first[i].position == second[i].position);
        CHECK(first[i].pulses == second[i].pulses);
    }
    bool differs = other.size() != first.size();
    for (std::size_t i = 0; !differs && i < first.size(); ++i) {
        differs = first[i].start != other[i].start;
    }
    CHECK(differs);
    // The seed of a map name does not depend on the platform.
    CHECK(Lightning::seed_from("Maps/m05.e4m") == Lightning::seed_from("Maps/m05.e4m"));
    CHECK(Lightning::seed_from("Maps/m05.e4m") != Lightning::seed_from("Maps/m06.e4m"));
    CHECK(Lightning::seed_from("Maps/m05.e4m") != Lightning::seed_from("Maps/m05.e4m", 1));
}

TEST_CASE("lightning: the frame rate does not change the bolts") {
    // Slots are rolled from the clock, so 10 and 60 frames per second find the same bolts.
    Lightning slow(5), fast(5);
    std::vector<Strike> a, b;
    for (double t = 0; t < 120; t += 0.1) {
        slow.update(t, 0.9f, {}, &a);
    }
    for (double t = 0; t < 120; t += 1.0 / 60.0) {
        fast.update(t, 0.9f, {}, &b);
    }
    REQUIRE(!a.empty());
    CHECK(a.size() == b.size());
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        CHECK(a[i].start == b[i].start);
    }
}

TEST_CASE("lightning: a bolt is near the camera, quick, with one to three pulses") {
    Lightning l(42);
    const Vec3 centre{500, -300, 10};
    std::vector<Strike> all;
    for (double t = 0; t < 1200; t += 0.2) {
        l.update(t, 1.0f, centre, &all);
    }
    REQUIRE(all.size() > 100);
    std::size_t by_pulses[4] = {};
    const LightningSettings& s = l.settings();
    for (const Strike& k : all) {
        const float metres = k.distance / s.units_per_metre;
        CHECK(metres >= s.min_distance_m - 1);
        CHECK(metres <= s.max_distance_m + 1);
        CHECK(std::hypot(k.position.x - centre.x, k.position.y - centre.y) == doctest::Approx(k.distance).epsilon(1e-3));
        CHECK(std::hypot(k.to_strike.x, k.to_strike.y) == doctest::Approx(1.0f));
        REQUIRE(k.pulses >= 1);
        REQUIRE(k.pulses <= 3);
        ++by_pulses[k.pulses];
        CHECK(k.pulse_at[0] == 0.0f);
        for (std::uint32_t i = 1; i < k.pulses; ++i) {
            CHECK(k.pulse_at[i] > k.pulse_at[i - 1]);
        }
        CHECK(k.pulse_at[k.pulses - 1] <= 0.3f);
        CHECK(k.length <= 0.6f);
        CHECK(k.strength >= 0.6f);
        CHECK(k.strength <= 1.0f);
    }
    CHECK(by_pulses[1] > 0);
    CHECK(by_pulses[2] > 0);
    CHECK(by_pulses[3] > 0);
}

TEST_CASE("lightning: the flash rises quickly, falls away and is brighter when the bolt is near") {
    LightningSettings s;
    CHECK(pulse_shape(-0.1f, s) == 0.0f);
    CHECK(pulse_shape(s.pulse_rise_seconds, s) == doctest::Approx(1.0f));
    CHECK(pulse_shape(0.5f * s.pulse_rise_seconds, s) == doctest::Approx(0.5f));
    CHECK(pulse_shape(0.1f, s) < 0.1f);

    // The bolts of a run; the flash of the nearest and the farthest bolt that is alone for a second.
    Lightning l(3);
    std::vector<Strike> all;
    for (double t = 0; t < 600; t += 0.1) {
        l.update(t, 1.0f, {}, &all);
    }
    const auto alone = [&](const Strike& k) {
        for (const Strike& o : all) {
            if (&o != &k && std::abs(o.start - k.start) < 2.0) {
                return false;
            }
        }
        return true;
    };
    const Strike* nearest = nullptr;
    const Strike* farthest = nullptr;
    for (const Strike& k : all) {
        if (!alone(k)) {
            continue;
        }
        nearest = !nearest || k.distance < nearest->distance ? &k : nearest;
        farthest = !farthest || k.distance > farthest->distance ? &k : farthest;
    }
    REQUIRE(nearest);
    REQUIRE(farthest);
    REQUIRE(nearest != farthest);
    // Replays the schedule and looks at the sky just after each bolt's first pulse began.
    Lightning replay(3);
    std::vector<Strike> seen;
    float near_flash = 0, far_flash = 0;
    const double peak_near = nearest->start + s.pulse_rise_seconds, peak_far = farthest->start + s.pulse_rise_seconds;
    for (double u = 0; u < 600; u += 1.0 / 240.0) {
        replay.update(u, 1.0f, {}, &seen);
        const Flash f = replay.flash(u);
        CHECK(f.amount >= 0.0f);
        CHECK(f.amount <= 1.0f);
        if (std::abs(u - peak_near) < 0.004) {
            near_flash = std::max(near_flash, f.amount);
        }
        if (std::abs(u - peak_far) < 0.004) {
            far_flash = std::max(far_flash, f.amount);
        }
    }
    CHECK(near_flash > 0.3f);
    CHECK(far_flash > 0.0f);
    CHECK(near_flash > far_flash);
    // Long after the last bolt, the sky is dark again.
    CHECK(replay.flash(10000).amount == 0.0f);
}

TEST_CASE("lightning: a clock that jumps does not replay the past") {
    Lightning l(11);
    std::vector<Strike> got;
    l.update(0, 1.0f, {}, &got);
    got.clear();
    l.update(5000, 1.0f, {}, &got); // an hour and more later: only the slots around it
    CHECK(got.size() <= 6);
    got.clear();
    l.update(10, 1.0f, {}, &got); // back in time: starts again from there
    CHECK(got.size() <= 2);
}

TEST_CASE("storm flash: a bluish directional light and a brighter sky, switchable and scaled") {
    StormSettings settings;
    Flash flash;
    flash.amount = 1.0f;
    flash.to_strike = {1, 0, 0};

    FrameParams calm;
    FrameParams lit = calm;
    apply_flash(lit, flash, settings);
    REQUIRE(lit.light_count == calm.light_count + 1);
    const Light& l = lit.lights[calm.light_count];
    CHECK(l.type == Light::Type::Directional);
    CHECK(l.color.z > l.color.x); // bluish white
    CHECK(l.color.x > 0.1f);      // by day (the default frame is lit by a sun): a modest light
    CHECK(l.direction.x < 0);     // it travels away from the bolt's side
    CHECK(l.direction.z < 0);     // and down
    CHECK(lit.background.z > calm.background.z);
    CHECK(lit.sky_ambient.x > calm.sky_ambient.x);

    StormSettings off = settings;
    off.flashes = false;
    FrameParams none = calm;
    apply_flash(none, flash, off);
    CHECK(none.light_count == calm.light_count);
    CHECK(none.background == calm.background);

    StormSettings half = settings;
    half.flash_strength = 0.5f;
    FrameParams softer = calm;
    apply_flash(softer, flash, half);
    CHECK(softer.lights[calm.light_count].color.z == doctest::Approx(0.5f * l.color.z));

    // A full list gives up its last light, not the memory beyond it.
    FrameParams full = calm;
    full.light_count = kMaxLights;
    apply_flash(full, flash, settings);
    CHECK(full.light_count == kMaxLights);
    CHECK(full.lights[kMaxLights - 1].type == Light::Type::Directional);
    CHECK(full.lights[kMaxLights - 1].color.z == doctest::Approx(l.color.z));

    // No flash, no change.
    FrameParams same = calm;
    apply_flash(same, Flash{}, settings);
    CHECK(same.light_count == calm.light_count);
}

TEST_CASE("storm flash at night: a strong key light, hardly any ambient light, a violet sky") {
    StormSettings settings;
    Flash flash;
    flash.amount = 1.0f;
    flash.to_strike = {0, 1, 0};

    FrameParams day; // the default sun
    FrameParams night;
    night.daylight_on = true;
    for (Vec3& c : night.daylight) {
        c = {0.03f, 0.035f, 0.05f};
    }
    night.sky_ambient = night.ground_ambient = {0.03f, 0.035f, 0.05f};
    night.background = {0.02f, 0.03f, 0.06f};
    night.lights[0].color = {0.02f, 0.02f, 0.03f};

    FrameParams lit_day = day, lit_night = night;
    apply_flash(lit_day, flash, settings);
    apply_flash(lit_night, flash, settings);
    const Light& by_day = lit_day.lights[day.light_count];
    const Light& by_night = lit_night.lights[night.light_count];
    CHECK(by_night.color.z > 1.5f * by_day.color.z);
    // It comes from the bolt's side and from above: it travels away from +Y and down.
    CHECK(by_night.direction.y < -0.5f);
    CHECK(by_night.direction.z < -0.4f);
    // The ambient light by night gains less than by day (a flat look comes from ambient light).
    CHECK(lit_night.sky_ambient.z - night.sky_ambient.z < lit_day.sky_ambient.z - day.sky_ambient.z);
    CHECK(lit_night.sky_ambient.z - night.sky_ambient.z < 0.1f);
    // The sky behind goes pale violet: blue and red above green, and no flat grey.
    const Vec3 sky = lit_night.background;
    CHECK(sky.z > sky.y);
    CHECK(sky.x > sky.y);
    CHECK(sky.z < 0.4f); // not a bright fog
}

TEST_CASE("storm sky: darker and greyer with the storm, fog comes closer, calm changes nothing") {
    FrameParams calm;
    calm.fog_start = 30000;
    calm.fog_end = 80000;
    FrameParams same = calm;
    apply_storm_sky(same, 0.0f, 0.0f);
    CHECK(same.background == calm.background);
    CHECK(same.lights[0].color == calm.lights[0].color);

    FrameParams storm = calm;
    apply_storm_sky(storm, 1.0f, 1.0f);
    CHECK(storm.lights[0].color.x < 0.3f * calm.lights[0].color.x);
    CHECK(storm.sky_ambient.x < calm.sky_ambient.x);
    CHECK(storm.background.z < calm.background.z);
    // Greyer: the blue of the sky is less far from its red.
    CHECK(storm.background.z - storm.background.x < calm.background.z - calm.background.x);
    CHECK(storm.fog_end < calm.fog_end);
    CHECK(storm.fog_start < calm.fog_start);

    // Without fog (the default's huge distances) the fog stays off.
    FrameParams nofog;
    apply_storm_sky(nofog, 1.0f, 1.0f);
    CHECK(nofog.fog_end > 1e20f);

    // Rain alone darkens a little, less than a storm.
    CHECK(storm_darkness(0, 1) > 0);
    CHECK(storm_darkness(0, 1) < storm_darkness(1, 1));
    CHECK(storm_darkness(2, 2) == 1.0f);

    // The time-of-day light dims too, and the side away from the sun gets more like the side towards it.
    FrameParams day;
    day.daylight_on = true;
    for (std::uint32_t i = 0; i < kDaylightColumns; ++i) {
        const float v = 0.2f + 0.2f * static_cast<float>(i);
        day.daylight[i] = {v, v, v};
    }
    FrameParams dark = day;
    apply_storm_sky(dark, 1.0f, 0.0f);
    CHECK(dark.daylight[kDaylightColumns - 1].x < day.daylight[kDaylightColumns - 1].x);
    const float contrast_before = day.daylight[kDaylightColumns - 1].x / day.daylight[0].x;
    const float contrast_after = dark.daylight[kDaylightColumns - 1].x / dark.daylight[0].x;
    CHECK(contrast_after < contrast_before);
}

TEST_CASE("storm: a placed bolt flashes from its side and dies away") {
    using namespace oe;
    const render::Strike strike = render::placed_strike({0, 20000, 0}, {0, 0, 100}, 42);
    CHECK(strike.to_strike.y == doctest::Approx(1));
    CHECK(render::strike_flash(strike, 0).amount == 0);
    CHECK(render::strike_flash(strike, 0.01f).amount > 0.8f);
    CHECK(render::strike_flash(strike, strike.length + 0.01f).amount == 0);
    CHECK(strike.length < 1); // as long as studio::ClipView::bolts holds one
}
