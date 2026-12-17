// Lit house windows at night (render/night_windows): the schedule, the set of a map, the quads and
// the ground light. Pure CPU.

#include "oe/render/night_windows.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <string_view>
#include <vector>

using namespace oe;
using namespace oe::render;

namespace {

constexpr double kHourSeconds = 3600;

// A city of `count` windows over many buildings, as a set.
NightWindowSet city(std::string_view map, std::uint32_t buildings, std::uint32_t per_building,
                    const model::DayCycle& cycle = {}) {
    NightWindowSet set;
    set.reset(map, cycle);
    for (std::uint32_t b = 0; b < buildings; ++b) {
        std::vector<WindowRect> windows;
        for (std::uint32_t i = 0; i < per_building; ++i) {
            WindowRect w;
            w.center = {static_cast<float>(b % 40) * 900 + static_cast<float>(i % 8) * 90,
                        static_cast<float>(b / 40) * 900, 300 + static_cast<float>(i / 8) * 200};
            w.normal = {0, -1, 0};
            w.half_width = 35;
            w.half_height = 50;
            w.above_base = w.center.z;
            windows.push_back(w);
        }
        set.add_building(1000 + b, windows);
    }
    set.build();
    return set;
}

NightWindowSettings settings(float density = 1, bool ground = false) {
    NightWindowSettings s;
    s.on = true;
    s.density = density;
    s.ground_light = ground;
    return s;
}

// Share of the windows lit at `hour` (a decimal hour after midnight, possibly past 24).
double share_lit(NightWindowSet& set, double hour, float density = 1) {
    set.update(hour * kHourSeconds, settings(density));
    return static_cast<double>(set.lit_count()) / static_cast<double>(set.window_count());
}

} // namespace

TEST_CASE("night windows: the seed is the map's name, whatever its folder, case or extension") {
    CHECK(window_map_seed("Maps/Freeplay.e4m") == window_map_seed("mod:maps\\freeplay.E4M"));
    CHECK(window_map_seed("freeplay") == window_map_seed("Maps/freeplay.e4m"));
    CHECK(window_map_seed("freeplay") != window_map_seed("freeplay2"));
    // FNV-1a of "freeplay": the same on every machine.
    CHECK(window_map_seed("freeplay") == 0x108b7822d5722f31ull);
}

TEST_CASE("night windows: a window's plan depends only on map, building and index") {
    const auto seed = window_map_seed("freeplay");
    const model::DayCycle cycle;
    const WindowPlan a = plan_window(seed, 7, 3, cycle);
    const WindowPlan b = plan_window(seed, 7, 3, cycle);
    CHECK(a.rank == b.rank);
    CHECK(a.on_from == b.on_from);
    CHECK(a.off_at == b.off_at);
    CHECK(a.color == b.color);
    // The first number drawn, computed outside with the same integer arithmetic.
    CHECK(a.rank == doctest::Approx(0.31984198f));
    CHECK(plan_window(seed, 7, 4, cycle).rank != a.rank);
    CHECK(plan_window(seed, 8, 3, cycle).rank != a.rank);
    CHECK(plan_window(window_map_seed("other"), 7, 3, cycle).rank != a.rank);
}

TEST_CASE("night windows: dark by day, mostly lit in the evening, fewer through the night") {
    NightWindowSet set = city("freeplay", 60, 40);
    REQUIRE(set.window_count() == 2400);
    CHECK(share_lit(set, 12) == 0);
    CHECK(share_lit(set, 15) == 0);
    CHECK(!set.lit());
    const double evening = share_lit(set, 21);
    const double eleven = share_lit(set, 23);
    const double midnight = share_lit(set, 24);
    const double two = share_lit(set, 26);
    const double three = share_lit(set, 27);
    CHECK(evening > 0.85);
    CHECK(eleven > 0.8);
    CHECK(midnight < eleven);
    CHECK(midnight > 0.3);
    CHECK(midnight < 0.75);
    CHECK(two < midnight);
    // A few stay on all night.
    CHECK(three > 0.03);
    CHECK(three < 0.2);
    // Most are off between 23:00 and 01:00.
    CHECK(share_lit(set, 25.2) < 0.4);
    // Back to dark after dawn.
    CHECK(share_lit(set, 9) == 0);
}

TEST_CASE("night windows: a few come on again before dawn") {
    NightWindowSet set = city("freeplay", 60, 40);
    const double deep = share_lit(set, 27.5); // 03:30
    const double dawn = share_lit(set, 29.5); // 05:30
    CHECK(dawn > deep);
}

TEST_CASE("night windows: the evening does not start all at once") {
    NightWindowSet set = city("freeplay", 60, 40);
    const double at_dusk = share_lit(set, 17.8);
    const double later = share_lit(set, 18.5);
    const double hour_after = share_lit(set, 19.3);
    CHECK(at_dusk < 0.1);
    CHECK(later > at_dusk);
    CHECK(hour_after > later);
    CHECK(hour_after > 0.9);
}

TEST_CASE("night windows: density is the share that can ever light") {
    NightWindowSet set = city("freeplay", 60, 40);
    const double full = share_lit(set, 21, 1.0f);
    const double half = share_lit(set, 21, 0.5f);
    const double none = share_lit(set, 21, 0.0f);
    CHECK(half == doctest::Approx(full * 0.5).epsilon(0.1));
    CHECK(none == 0);
    // Turning it back up lights the same windows again.
    CHECK(share_lit(set, 21, 1.0f) == doctest::Approx(full));
}

TEST_CASE("night windows: off means nothing lit and nothing changes") {
    NightWindowSet set = city("freeplay", 20, 20);
    NightWindowSettings s = settings();
    set.update(21 * kHourSeconds, s);
    CHECK(set.lit());
    s.on = false;
    CHECK(set.update(21 * kHourSeconds, s));
    CHECK(!set.lit());
    set.mark_taken();
    // Daytime and idle: a call does no work and changes nothing.
    CHECK(!set.update(21 * kHourSeconds + 1, s));
    for (const auto& cell : set.cells()) {
        CHECK(!cell.changed);
    }
}

TEST_CASE("night windows: the levels fade, they do not jump") {
    NightWindowSet set = city("freeplay", 20, 5);
    // Over a night every window's level moves smoothly: at most a few per cent a second.
    for (const auto& placed : set.windows()) {
        float last = window_level(placed.plan, 15 * kHourSeconds);
        for (double t = 15 * kHourSeconds; t < 32 * kHourSeconds; t += 5) {
            const float level = window_level(placed.plan, t);
            REQUIRE(std::fabs(level - last) < 0.06f);
            last = level;
        }
    }
}

TEST_CASE("night windows: the same map is the same city, another map another one") {
    NightWindowSet a = city("freeplay", 30, 30);
    NightWindowSet b = city("Maps/FREEPLAY.e4m", 30, 30);
    NightWindowSet c = city("m05", 30, 30);
    a.update(24.2 * kHourSeconds, settings());
    b.update(24.2 * kHourSeconds, settings());
    c.update(24.2 * kHourSeconds, settings());
    REQUIRE(a.window_count() == b.window_count());
    CHECK(a.lit_count() == b.lit_count());
    CHECK(a.lit_count() != c.lit_count());
    for (std::size_t i = 0; i < a.cells().size(); ++i) {
        for (std::size_t k = 0; k < a.cells()[i].vertices.size(); ++k) {
            REQUIRE(a.cells()[i].vertices[k].color == b.cells()[i].vertices[k].color);
        }
    }
}

TEST_CASE("night windows: the schedule follows the map's dusk and dawn") {
    model::DayCycle long_day;
    long_day.night_from = 20.5f * 3600;
    long_day.night_to = 4.7f * 3600;
    NightWindowSet set = city("freeplay", 40, 30, long_day);
    CHECK(share_lit(set, 19) == 0);
    CHECK(share_lit(set, 22.5) > 0.85);
    CHECK(share_lit(set, 12) == 0);
    // A cycle that makes no sense (dawn before dusk) falls back to a plain evening and morning.
    model::DayCycle broken;
    broken.night_from = 3600;
    broken.night_to = 7200;
    const model::DayCycle fixed = window_cycle(broken);
    CHECK(fixed == model::DayCycle{});
}

TEST_CASE("night windows: doors stay dark") {
    CHECK(window_is_door(0, 2.0f * 65));      // a door: its sill at the foot, tall
    CHECK(window_is_door(10, 3.0f * 65));     // a glass door or a shopfront
    CHECK(!window_is_door(1.0f * 65, 1.2f * 65)); // a window with a sill
    CHECK(!window_is_door(0, 0.8f * 65));     // a low opening at the foot is no door
    NightWindowSet set;
    set.reset("freeplay", {});
    WindowRect door{{0, 0, 70}, {0, -1, 0}, 40, 70, 70};
    WindowRect window{{200, 0, 300}, {0, -1, 0}, 35, 50, 300};
    CHECK(set.add_building(1, std::array{door, window, window}) == 2);
    CHECK(set.door_count() == 1);
    set.build();
    CHECK(set.window_count() == 2);
}

TEST_CASE("night windows: a burning building's windows are dark") {
    NightWindowSet set = city("freeplay", 10, 20);
    set.update(21 * kHourSeconds, settings());
    const auto before = set.lit_count();
    REQUIRE(before > 100);
    set.set_dark_buildings({1000, 1001, 1002});
    set.update(21 * kHourSeconds, settings());
    CHECK(set.lit_count() < before);
    std::size_t in_dark = 0;
    for (const auto& w : set.windows()) {
        if (w.building >= 1003) {
            continue;
        }
        const auto& v = set.cells()[w.cell].vertices[std::size_t{w.slot} * 4];
        in_dark += (v.color >> 24) != 0;
    }
    CHECK(in_dark == 0);
    set.set_dark_buildings({});
    set.update(21 * kHourSeconds, settings());
    CHECK(set.lit_count() == before);
}

TEST_CASE("night windows: only the vertices that changed are marked") {
    NightWindowSet set = city("freeplay", 200, 10); // spreads over several cells
    REQUIRE(set.cells().size() > 1);
    set.update(12 * kHourSeconds, settings());
    set.mark_taken();
    CHECK(!set.update(12.01 * kHourSeconds, settings()));
    CHECK(set.update(21 * kHourSeconds, settings()));
    bool any = false;
    for (const auto& cell : set.cells()) {
        any = any || cell.changed;
    }
    CHECK(any);
    set.mark_taken();
    // A moment later nothing visible moved much, and a call within ten seconds does nothing.
    CHECK(!set.update(21 * kHourSeconds + 3, settings()));
}

TEST_CASE("night windows: quads sit on the facade, face out and carry their light in the alpha") {
    WindowRect rect;
    rect.center = {100, 200, 300};
    rect.normal = {1, 0, 0};
    rect.half_width = 40;
    rect.half_height = 60;
    Vertex v[4];
    window_quad(rect, {1, 0.5f, 0.25f}, 128, v);
    for (const Vertex& k : v) {
        CHECK(k.position.x == doctest::Approx(100 + NightWindowSet::kLift));
        CHECK(k.normal == Vec3{1, 0, 0});
        CHECK((k.color >> 24) == 128);
        CHECK((k.color & 0xff) == 255);
    }
    // Inset in the glass: smaller than the opening, centred on it.
    CHECK(std::fabs(v[0].position.y - v[3].position.y) == doctest::Approx(2 * 40 * NightWindowSet::kInsetWidth));
    CHECK(v[0].position.z - v[1].position.z == doctest::Approx(2 * 60 * NightWindowSet::kInsetHeight));
    CHECK((v[0].position.y + v[3].position.y) / 2 == doctest::Approx(200));
    // The first corner is the top left seen from outside, the last the top right. Looking along -x
    // with z up, right is +y.
    CHECK(v[0].position.y < v[3].position.y);
    CHECK(v[0].position.z == v[3].position.z);
}

TEST_CASE("night windows: the glow picture is soft at the edge and brighter inside") {
    const auto image = window_glow_image(32);
    REQUIRE(image.size() == 32 * 32 * 4);
    CHECK(image[3] == 0);                                  // the corner is clear
    const std::size_t middle = (std::size_t{20} * 32 + 8) * 4; // inside, off the bar
    CHECK(image[middle + 3] == 255);
    CHECK(image[middle] > 150);
}

TEST_CASE("night windows: ground light comes from low lit windows, in steps, and only when asked") {
    NightWindowSet set = city("freeplay", 40, 40);
    NightWindowSettings s = settings(1, true);
    set.update(21 * kHourSeconds, s);
    const auto revision = set.ground_revision();
    REQUIRE(!set.ground_lamps().empty());
    // Only windows within a few metres of the ground (the first rows of the test city).
    std::size_t low = 0;
    for (const auto& w : set.windows()) {
        low += w.rect.above_base <= NightWindowSet::kGroundHeight;
    }
    CHECK(set.ground_lamps().size() <= low);
    for (const LampGpu& l : set.ground_lamps()) {
        CHECK(l.range == NightWindowSet::kGroundRange);
        CHECK(l.color[0] > 0);
    }
    // The lamps stand a little off the wall (the facade faces -y).
    CHECK(set.ground_lamps()[0].position[1] < set.windows()[0].rect.center.y + 1);
    // The reach covers every one of them.
    const Aabb reach = set.ground_reach();
    for (const LampGpu& l : set.ground_lamps()) {
        CHECK(l.position[0] >= reach.min.x);
        CHECK(l.position[0] <= reach.max.x);
    }
    // A few seconds on, the same list (no new bake).
    set.update(21 * kHourSeconds + 20, s);
    CHECK(set.ground_revision() == revision);
    // Hours on, fewer windows are lit: a new list.
    set.update(25.5 * kHourSeconds, s);
    CHECK(set.ground_revision() != revision);
    CHECK(set.ground_lamps().size() < low);
    // Off in the setting: none.
    s.ground_light = false;
    set.update(25.5 * kHourSeconds + 30, s);
    CHECK(set.ground_lamps().empty());
}
