// What a light sidecar adds to the renderer (lights step 8): the beam shapes, beacon angles and
// pattern clock, the bake of rules and beacons, the frame records, and the emergency shadows.

#include "oe/render/beacons.hpp"
#include "oe/render/emergency_shadows.hpp"
#include "oe/render/light_shapes.hpp"
#include "oe/render/lights.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace oe;
using namespace oe::render;

namespace {

const model::Image kWhite{2, 2, std::vector<std::uint8_t>(16, 255)};

const model::Image* textures(LightTextureKind, const std::string&) {
    return &kWhite;
}

const Aabb kBox{{-200, -80, 0}, {200, 80, 150}};
constexpr std::uint16_t kBlue = 1u << static_cast<unsigned>(model::LightGroup::Blue);

model::Light blue_lamp(std::uint32_t id, Vec3 at) {
    model::Light l;
    l.id = id;
    l.group = model::LightGroup::Blue;
    l.position = at;
    l.corona = model::Corona{"corona.tga", 20};
    l.flash.rate_hz = 2;
    return l;
}

// Two blue lamps: one taken over by stage1 (a pattern) and stage3 (steady flash), one replaced by
// a beacon in stage3; a new amber lamp in the traffic advisor.
model::LightSetup setup() {
    model::LightSetup s;
    s.blue_switch = {"stage3"};
    model::SetupLight left;
    left.id = "left";
    left.legacy = {1};
    s.lights.push_back(left);
    model::SetupLight amber;
    amber.id = "amber";
    amber.position = Vec3{-190, 0, 120};
    amber.color = model::Color8{255, 160, 0, 255};
    amber.shape = model::LightShape::Linear;
    amber.direction = Vec3{-1, 0, 0};
    s.lights.push_back(amber);
    model::Beacon beacon;
    beacon.id = "roof";
    beacon.position = {0, 0, 160};
    beacon.beams = 2;
    beacon.groups = {"ta", "stage3"};
    beacon.replaces = {2};
    s.beacons.push_back(beacon);
    model::StepPattern pattern;
    pattern.id = "double";
    pattern.bpm = 600;
    pattern.steps = 4;
    pattern.rows = {{{"left"}, model::WigWag::None, 0b0101}};
    s.patterns.push_back(pattern);
    s.groups = {{"stage1", 1, {}, {"double"}}, {"stage3", 3, {"left"}, {}}, {"ta", 10, {"amber"}, {}}};
    return s;
}

} // namespace

TEST_CASE("light shapes: wide is broad, a bar head is wide sideways and narrow up and down") {
    const Vec3 ahead{1, 0, 0};
    const auto at = [](float degrees_side, float degrees_up) {
        const float a = degrees_side * 3.14159265f / 180, b = degrees_up * 3.14159265f / 180;
        return Vec3{std::cos(b) * std::cos(a), std::cos(b) * std::sin(a), std::sin(b)};
    };
    CHECK(wide_gain(ahead, ahead) == doctest::Approx(0.85f));
    CHECK(wide_gain(at(45, 0), ahead) > 0.8f);
    CHECK(wide_gain(at(180, 0), ahead) == 0);
    CHECK(linear_gain(ahead, ahead) == doctest::Approx(1.0f));
    CHECK(linear_gain(at(45, 0), ahead) > 0.8f);
    CHECK(linear_gain(at(0, 20), ahead) < 0.45f);
    CHECK(linear_gain(at(0, 45), ahead) == 0);
    CHECK(linear_gain(at(180, 0), ahead) == 0);
    CHECK(linear_gain({0, 0, 1}, ahead) == 0); // straight up does not divide by zero
}

TEST_CASE("light shapes: a low beam has a sharp cut-off, soft sides and a weak foreground") {
    const Vec3 ahead{1, 0, 0};
    const auto at = [](float side, float up) {
        const float l = std::sqrt(1 + side * side + up * up);
        return Vec3{1 / l, side / l, up / l};
    };
    const float cone = std::cos(0.6f);
    const float hot = head_gain(at(0, -0.03f), ahead, cone);
    CHECK(hot > 0.9f);
    CHECK(head_gain(at(0, 0.03f), ahead, cone) < 0.1f * hot);
    CHECK(head_gain(at(0, -0.3f), ahead, cone) < 0.2f * hot);
    CHECK(head_gain(at(0.4f, -0.03f), ahead, cone) < 0.5f * hot);
    CHECK(head_gain(at(0.4f, -0.03f), ahead, cone) > 0.1f * hot);
    CHECK(head_gain(at(0.8f, -0.03f), ahead, cone) == 0);
    CHECK(head_gain(at(-0.2f, 0.01f), ahead, cone) > 3 * head_gain(at(0.2f, 0.01f), ahead, cone));
    CHECK(head_gain(at(0, 0.5f), ahead, cone) == 0);
    CHECK(head_gain({0, 0, 1}, ahead, cone) == 0); // straight up does not divide by zero
}

TEST_CASE("headlight fog mode: fog, snow and heavy rain, not a drizzle") {
    CHECK(headlight_fog(0, 0, 0) == 0);
    CHECK(headlight_fog(0.05f, 0, 0.4f) == 0);
    CHECK(headlight_fog(0.5f, 0, 0) == 1);
    CHECK(headlight_fog(0, 0.6f, 0) == 1);
    CHECK(headlight_fog(0, 0, 0.9f) == doctest::Approx(1));
    CHECK(headlight_fog(-1, -1, -1) == 0);
}

TEST_CASE("beacon angle: spinning, held, sweeping and frozen") {
    model::Beacon b;
    b.id = "a";
    b.rpm = 60; // 360 degrees a second
    CHECK(beacon_angle(b, {}, 0) == 0);
    CHECK(beacon_angle(b, {}, 0.25) == doctest::Approx(90));
    b.sweep = {{-60.0f, 60.0f}};
    b.rpm = 10; // 60 degrees a second
    CHECK(beacon_angle(b, {}, 0) == doctest::Approx(-60));
    CHECK(beacon_angle(b, {}, 2) == doctest::Approx(60));
    CHECK(beacon_angle(b, {}, 3) == doctest::Approx(0));
    CHECK(beacon_angle(b, {}, 4) == doctest::Approx(-60));
    std::vector<model::BeaconControl> controls(2);
    controls[1].beacon = "other"; // another beacon's does not matter
    controls[1].has_angle = true;
    controls[0].has_angle = true; // all of them
    controls[0].angle = 90;
    CHECK(beacon_angle(b, controls, 5) == 90);
    controls[1] = {};
    controls[1].beacon = "a"; // this one's own wins
    controls[1].frozen = true;
    controls[1].frozen_at = 3;
    CHECK(beacon_angle(b, controls, 7.5) == doctest::Approx(0));
    CHECK(beacon_angle(b, controls, 17.5, 10) == doctest::Approx(beacon_angle(b, {}, 13)));
}

TEST_CASE("pattern clock: steps, wrapping and a vehicle's own offset") {
    CHECK(pattern_step(600, 4, 0) == 0);
    CHECK(pattern_step(600, 4, 0.15) == 1);
    CHECK(pattern_step(600, 4, 0.399) == 3);
    for (const double t : {0.05, 0.55, 700.3}) {
        CHECK(pattern_step(100, 7, t) == pattern_step(100, 7, t + kLightTimeWrap));
    }
    CHECK(pattern_offset(3) == pattern_offset(3));
    CHECK(pattern_offset(3) != pattern_offset(4));
    CHECK(pattern_offset(7) < kLightTimeWrap);
}

TEST_CASE("sidecar bake: rules by priority, owned lamps, beacons and shape bits") {
    const std::vector<model::Light> part{blue_lamp(1, {0, 40, 150}), blue_lamp(2, {0, -40, 150})};
    const PlacedLights placed[] = {{&part, Mat4{}}};
    LightLibrary lib;
    auto s = setup();
    auto& link = s.surfaces.emplace_back();
    link.mesh = "led";
    link.light = "left";
    const auto set = lib.add(placed, kBox, textures, &s);
    REQUIRE(set);
    const LightSetRange& range = lib.set(*set);
    CHECK(range.sidecar());
    CHECK(range.group_names == std::vector<std::string>{"stage1", "stage3", "ta"});
    CHECK(range.blue_mask == 0b010);
    CHECK(range.beacon_masks == std::vector<std::uint32_t>{0b110});
    CHECK(range.record_count == 4); // two legacy lamps, the amber one and the beacon
    CHECK(range.has_emergency);
    CHECK(range.shadow_origin.z > 150);

    const auto record = [&](std::uint32_t id) -> const LightRecordGpu& {
        const auto at = std::find(range.ids.begin(), range.ids.end(), id);
        REQUIRE(at != range.ids.end());
        return lib.records()[range.first_record + static_cast<std::size_t>(at - range.ids.begin())];
    };
    const LightRecordGpu& left = record(1);
    CHECK((left.flags & kRecordOwned) != 0);
    REQUIRE((left.rules >> 20) == 2);
    const LightRuleGpu* rules = lib.rules().data() + (left.rules & 0xfffff);
    CHECK((rules[0].what & 31) == 1); // stage3 first, by its own flash
    CHECK((rules[0].what >> 16) == 0);
    CHECK((rules[1].what & 31) == 0); // stage1 by the pattern
    CHECK((rules[1].what >> 16) == 4);
    CHECK(rules[1].on_low == 0b0101);
    CHECK(rules[1].frequency == doctest::Approx(2.5f));
    LightFrameBuilder builder;
    LightSwitches switches;
    const std::vector<std::string> active{"stage1"};
    switches.on_groups = active;
    switches.sync = 2;
    const auto linked =
        std::ranges::find_if(range.linked_records, [](const auto& pair) { return pair.first == "left"; });
    REQUIRE(linked != range.linked_records.end());
    const auto level = [&](double t) {
        builder.begin(lib, nullptr, t, 0.016, false);
        const auto* object = builder.add(*set, Mat4{}, switches);
        REQUIRE(object);
        return linked_light_level(builder.frame(), *object, linked->second);
    };
    CHECK(level(0.05) == 1);
    CHECK(level(0.15) == 0);
    CHECK(level(0.25) == 1);
    const std::vector<std::uint32_t> disabled{1};
    switches.disabled = disabled;
    CHECK(level(0.25) == 0);
    const LightRecordGpu& replaced = record(2);
    CHECK((replaced.flags & kRecordOwned) == 0); // in no group: still the legacy switch
    REQUIRE((replaced.rules >> 20) == 2);
    CHECK(((lib.rules()[replaced.rules & 0xfffff].what >> 8) & 15) == 5); // hidden for the beacon

    int beams = 0, linear = 0;
    for (std::uint32_t i = 0; i < range.surface_count; ++i) {
        const std::uint32_t bits = lib.surfaces()[range.surface_first + i].record;
        beams += (bits >> 28) != 0 ? 1 : 0;
        linear += ((bits >> 24) & 3) == 2 ? 1 : 0;
        CHECK((bits & 0xffffff) >= range.first_record);
        CHECK((bits & 0xffffff) < range.first_record + range.record_count);
    }
    CHECK(beams == 2);
    CHECK(linear == 1);
    CHECK(range.far_count > 0);

    // The same lamps without a sidecar bake as before.
    LightLibrary plain;
    const auto before = plain.add(placed, kBox, textures);
    REQUIRE(before);
    CHECK_FALSE(plain.set(*before).sidecar());
    CHECK(plain.rules().empty());
    CHECK(plain.records()[0].rules == 0);
    CHECK(plain.records()[0].tint == 0xffffffffu);
}

TEST_CASE("sidecar bake: moved lamps, and polygons and quads of the sidecar's own") {
    std::vector<model::Light> part{blue_lamp(1, {0, 40, 150}), blue_lamp(1, {0, -40, 150})};
    model::LitPolygon polygon;
    polygon.points = {{0, 0, 10}, {10, 0, 10}, {10, 10, 10}, {0, 10, 10}};
    part.front().polygons.push_back(polygon);
    const PlacedLights placed[] = {{&part, translation({0, 0, 100})}}; // the part sits higher

    model::LightSetup s;
    s.moves.push_back({1, 1u, {7, 8, 9}}); // the second lamp of id 1
    model::SetupLight own;
    own.id = "new";
    own.position = Vec3{0, 0, 160};
    model::LitPolygon triangle;
    triangle.points = {{0, 0, 1}, {20, 0, 1}, {20, 20, 1}};
    own.polygons = {triangle};
    own.glow = model::GroundGlow{};
    own.glow->corners = {Vec3{0, 0, 0}, Vec3{100, 0, 0}, Vec3{100, 100, 0}, Vec3{0, 100, 0}};
    s.lights.push_back(own);

    LightLibrary lib;
    const auto set = lib.add(placed, kBox, textures, &s);
    REQUIRE(set);
    const LightSetRange& range = lib.set(*set);
    REQUIRE(range.record_count == 3);
    bool stayed = false, moved = false;
    for (std::uint32_t i = 0; i < range.record_count; ++i) {
        const LightRecordGpu& r = lib.records()[range.first_record + i];
        stayed |= r.position[1] == 40 && r.position[2] == 250;
        moved |= r.position[0] == 7 && r.position[1] == 8 && r.position[2] == 9;
    }
    CHECK(stayed);
    CHECK(moved);
    CHECK(range.brighten_count == 6 + 3); // the lamp's square and the sidecar's triangle
    CHECK(range.glow_count > 0);

    // A sidecar light that takes the lamps over replaces their polygons.
    model::LightSetup over;
    model::SetupLight take;
    take.id = "take";
    take.legacy = {1};
    take.polygons = {triangle};
    over.lights.push_back(take);
    LightLibrary replaced;
    const auto other = replaced.add(placed, kBox, textures, &over);
    REQUIRE(other);
    CHECK(replaced.set(*other).brighten_count == 3);

    // Lamps on an attached part (a light bar as a child prototype) are taken over all the same.
    const PlacedLights attached[] = {{&part, translation({0, 0, 100}), "bar"}};
    LightLibrary bar;
    const auto third = bar.add(attached, kBox, textures, &over);
    REQUIRE(third);
    CHECK(bar.set(*third).brighten_count == 3);
}

TEST_CASE("sidecar frame: groups on, the blue switch, beacon angles and shadow candidates") {
    const std::vector<model::Light> part{blue_lamp(1, {0, 40, 150}), blue_lamp(2, {0, -40, 150})};
    const PlacedLights placed[] = {{&part, Mat4{}}};
    LightLibrary lib;
    const model::LightSetup s = setup();
    const auto set = lib.add(placed, kBox, textures, &s);
    REQUIRE(set);

    LightFrameBuilder builder;
    builder.begin(lib, nullptr, 0.25, 1.0 / 60, true);
    LightSwitches off;
    builder.add(*set, Mat4{}, off);
    CHECK(builder.end(kLightAllParts, true).objects.empty()); // nothing on

    builder.begin(lib, nullptr, 0.25, 1.0 / 60, true);
    LightSwitches blue;
    blue.groups = kBlue;
    blue.object = 7;
    blue.sync = 2;
    builder.add(*set, translation({100, 200, 0}), blue);
    const LightFrame& frame = builder.end(kLightAllParts, true);
    REQUIRE(frame.objects.size() == 1);
    CHECK(frame.objects[0].mask == 0b010);
    CHECK(frame.objects[0].offset == 0);
    CHECK(frame.objects[0].beacons[0] == doctest::Approx(3.14159265f)); // 120 rpm, a quarter second
    CHECK(frame.beams);
    REQUIRE(frame.shadow_candidates.size() == 1);
    CHECK(frame.shadow_candidates[0].id == 7);
    CHECK(frame.shadow_candidates[0].origin.x == doctest::Approx(100).epsilon(0.5));

    CHECK(frame.ray_candidates.empty());
    builder.begin(lib, nullptr, 0.25, 1.0 / 60, true);
    builder.set_ray_lights(1, {});
    builder.set_shadow_casters(LightFrameBuilder::ShadowCasters::None);
    builder.add(*set, translation({100, 200, 0}), blue);
    blue.object = 8;
    builder.add(*set, translation({800, 200, 0}), blue);
    const auto& traced = builder.end(kLightAllParts, true);
    REQUIRE(traced.ray_candidates.size() == 1);
    CHECK(traced.ray_candidates.front().id == 7);
    CHECK(traced.shadow_candidates.empty());
    REQUIRE(traced.objects.size() == 2);
    CHECK(traced.objects[traced.ray_candidates.front().object].shadow[3] == -1);
    CHECK(traced.objects[0].ray_lamp + traced.objects[1].ray_lamp == 1);

    builder.begin(lib, nullptr, 0.25, 1.0 / 60, true);
    builder.set_ray_lights(kRayVehicles + 4, {});
    for (unsigned id = 16; id > 0; --id) {
        blue.object = id;
        builder.add(*set, translation({float(id) * 100, 0, 0}), blue);
    }
    const auto& convoy = builder.end(kLightAllParts, true);
    REQUIRE(convoy.ray_candidates.size() == 12);
    for (unsigned i = 0; i < convoy.ray_candidates.size(); ++i) {
        const auto& c = convoy.ray_candidates[i];
        CHECK(c.id == i + 1);
        CHECK(convoy.objects[c.object].ray_lamp == i + 1);
    }

    const std::vector<std::string> stage1{"stage1", "no such group"};
    builder.begin(lib, nullptr, 0.25, 1.0 / 60, true);
    LightSwitches staged;
    staged.on_groups = stage1;
    staged.object = 7;
    builder.add(*set, Mat4{}, staged);
    const LightFrame& second = builder.end(kLightAllParts, true);
    REQUIRE(second.objects.size() == 1);
    CHECK(second.objects[0].mask == 0b001);
    CHECK(second.objects[0].offset == doctest::Approx(pattern_offset(7)));
    CHECK_FALSE(second.beams);
}

TEST_CASE("sidecar bake: a light head's own model hides the lamp's lit polygon, not its corona") {
    std::vector<model::Light> part{blue_lamp(1, {0, 40, 150})};
    model::LitPolygon polygon;
    polygon.points = {{0, 0, 10}, {10, 0, 10}, {10, 10, 10}};
    part.back().polygons.push_back(polygon);
    const PlacedLights placed[] = {{&part, Mat4{}}};
    const auto bake = [&](const std::string& head) {
        model::LightSetup s = setup();
        s.surfaces.push_back({"left", "lens", "", head, {}, 1});
        LightLibrary lib;
        const auto set = lib.add(placed, kBox, textures, &s);
        REQUIRE(set);
        return std::pair{lib.set(*set).brighten_count, lib.set(*set).corona_count};
    };
    CHECK(bake("").first == 3);  // the vehicle's own mesh: a legacy model has none to show
    CHECK(bake("head.glb").first == 0);
    CHECK(bake("head.glb").second == bake("").second);
}

TEST_CASE("emergency shadows: the faces' view and moving against standing vehicles") {
    const Vec3 origin{1000, 2000, 300};
    const auto project = [&](std::uint32_t face, Vec3 p) {
        const Mat4 m = emergency_face(origin, face);
        float c[4] = {};
        for (std::size_t r = 0; r < 4; ++r) {
            c[r] = m.m[r][0] * p.x + m.m[r][1] * p.y + m.m[r][2] * p.z + m.m[r][3];
        }
        return std::array<float, 4>{c[0] / c[3], c[1] / c[3], c[2] / c[3], c[3]};
    };
    // Ahead of face 0, at 500: in the middle across; the level is just below the top.
    const auto level = project(0, {1500, 2000, 300});
    CHECK(level[0] == doctest::Approx(0).epsilon(0.001));
    CHECK(level[1] > 0.6f);
    CHECK(level[1] < 0.8f);
    CHECK(level[3] == doctest::Approx(500));
    CHECK(level[2] > 0);
    CHECK(level[2] < 1);
    CHECK(project(0, {1500, 1800, 300})[0] > 0);  // -y is its right
    CHECK(project(2, {1200, 2500, 300})[0] > 0);  // +x is the right of the +y face
    CHECK(project(3, {1000, 1500, 100})[3] > 0);

    const std::vector<model::Light> part{blue_lamp(1, {0, 0, 150})};
    const PlacedLights placed[] = {{&part, Mat4{}}};
    LightLibrary lib;
    const auto set = lib.add(placed, kBox, textures);
    REQUIRE(set);
    InstanceSet instances;
    instances.add(0, translation({300, 0, 0}), {{-50, -50, 0}, {50, 50, 100}}, 0, Mobility::Dynamic);

    LightFrameBuilder builder;
    EmergencyShadows shadows;
    LightSwitches on;
    on.groups = kBlue;
    on.object = 5;
    const auto frame_at = [&](double time, float x) -> const EmergencyShadowFrame& {
        builder.begin(lib, nullptr, time, 1.0 / 60, true);
        builder.set_shadow_casters(LightFrameBuilder::ShadowCasters::All);
        builder.add(*set, translation({x, 0, 0}), on);
        builder.end(kLightAllParts, true);
        return shadows.prepare(instances, builder, {0, 0, 0}, time);
    };
    CHECK(frame_at(1, 0).count == 4); // baked once
    CHECK(builder.frame().objects[0].shadow[3] == kEmergencyMoving + 1);
    for (int i = 0; i < 40; ++i) {
        CHECK(frame_at(1.1 + i * 0.01, 0).count == 0); // standing: kept
    }
    CHECK(builder.frame().objects[0].shadow[3] == kEmergencyMoving + 1);
    CHECK(frame_at(2, 50).count == 4); // moving: a map of the first four, every frame
    CHECK(builder.frame().objects[0].shadow[3] == 1);
    CHECK(frame_at(2.1, 90).count == 4);
    CHECK(frame_at(3, 90).count == 4); // standing again: baked where it is now
    CHECK(frame_at(3.1, 90).count == 0);
}

TEST_CASE("emergency shadows: shared caster scan matches independent face culls") {
    const std::vector<model::Light> part{blue_lamp(1, {0, 0, 150})};
    const PlacedLights placed[] = {{&part, Mat4{}}};
    LightLibrary lib;
    const auto set = lib.add(placed, kBox, textures);
    REQUIRE(set);
    LightFrameBuilder builder;
    EmergencyShadows shadows;
    LightSwitches on;
    on.groups = kBlue;
    on.object = 1;
    InstanceSet instances;
    std::uint32_t id = 0;
    for (int x = -6; x <= 6; ++x) {
        for (int y = -6; y <= 6; ++y) {
            ++id;
            const auto pose = translation({400.0f * static_cast<float>(x), 400.0f * static_cast<float>(y), 0});
            const auto mobility = id % 2 ? Mobility::Static : Mobility::Dynamic;
            const auto slot = instances.add(id % 5, pose, kBox, id, mobility, id % 7 != 0);
            if (id % 11 == 0) {
                instances.set_visible(slot, false);
            }
        }
    }
    // Include a tiny caster and a large sphere touching several faces from beyond the far plane.
    instances.add(3, translation({300, 0, 0}), {{-1, -1, -1}, {1, 1, 1}}, ++id);
    instances.add(1, translation({2800, 2800, 0}), {{-600, -600, -600}, {600, 600, 600}}, ++id);
    for (int step = 0; step < 2; ++step) {
        builder.begin(lib, nullptr, step, 0, true);
        builder.set_shadow_casters(LightFrameBuilder::ShadowCasters::All);
        builder.add(*set, translation({300.0f * static_cast<float>(step), 0, 0}), on);
        const auto& lights = builder.end(kLightAllParts, true);
        REQUIRE(lights.shadow_candidates.size() == 1);
        const auto& frame = shadows.prepare(instances, builder, {}, step);
        REQUIRE(frame.count == 4);
        CullFilter filter;
        filter.shadow_casters = true;
        filter.min_radius = 20;
        filter.body = vehicle_body(lights.objects.front().rows, lights.shadow_candidates.front().body);
        for (std::size_t face = 0; face < frame.count; ++face) {
            const auto& tile = frame.renders[face];
            DrawList expected;
            instances.cull(frustum_from(tile.view_projection), expected, filter);
            REQUIRE(tile.list.instances.size() == expected.instances.size());
            REQUIRE(tile.list.ranges.size() == expected.ranges.size());
            for (std::size_t i = 0; i < expected.instances.size(); ++i) {
                CHECK(tile.list.instances[i].bone_base == expected.instances[i].bone_base);
            }
            for (std::size_t i = 0; i < expected.ranges.size(); ++i) {
                CHECK(tile.list.ranges[i].mesh == expected.ranges[i].mesh);
                CHECK(tile.list.ranges[i].first == expected.ranges[i].first);
                CHECK(tile.list.ranges[i].count == expected.ranges[i].count);
            }
        }
    }
}

TEST_CASE("emergency shadows: every face looks the way it is named, covers what is ahead, not behind") {
    const Vec3 origin{-40, 25, 160};
    const Vec3 ahead[4] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
    for (std::uint32_t face = 0; face < 4; ++face) {
        const Mat4 m = emergency_face(origin, face);
        const auto clip = [&](Vec3 p) {
            float c[4] = {};
            for (std::size_t r = 0; r < 4; ++r) {
                c[r] = m.m[r][0] * p.x + m.m[r][1] * p.y + m.m[r][2] * p.z + m.m[r][3];
            }
            return std::array<float, 4>{c[0], c[1], c[2], c[3]};
        };
        const Vec3 f = ahead[face];
        // 400 units straight ahead, level with the point: in the middle across, inside depth.
        const auto in_front = clip({origin.x + 400 * f.x, origin.y + 400 * f.y, origin.z});
        CHECK(in_front[3] == doctest::Approx(400));
        CHECK(in_front[0] / in_front[3] == doctest::Approx(0).epsilon(0.001));
        CHECK(in_front[2] / in_front[3] > 0);
        CHECK(in_front[2] / in_front[3] < 1);
        // The same distance behind: never inside the face (w < 0), so a texel of it is not read.
        const auto behind = clip({origin.x - 400 * f.x, origin.y - 400 * f.y, origin.z});
        CHECK(behind[3] < 0);
        // The ground 65 units below and 300 ahead is inside the face's vertical range.
        const auto ground = clip({origin.x + 300 * f.x, origin.y + 300 * f.y, origin.z - 65});
        CHECK(ground[1] / ground[3] > -1);
        CHECK(ground[1] / ground[3] < 1);
    }
}

TEST_CASE("emergency shadows: a lamp far from the vehicle does not move the shadow's origin") {
    // Two beacons on the roof and a test light behind the car, as in the editor.
    const Vec3 roof[] = {{20, 20, 145}, {20, -20, 145}};
    const Vec3 behind_edge{-134, 0, 120};
    const Vec4 sphere{0, 0, 75, 200}; // the model's bounding sphere: middle, radius 200

    const auto only_roof = emergency_shadow_origin(roof);
    REQUIRE(only_roof);
    CHECK(only_roof->x == doctest::Approx(20));
    CHECK(only_roof->z == doctest::Approx(155));
    CHECK(stands_under(sphere, *only_roof));

    // At the car's rear edge the lamp is still one of the vehicle's, and the origin stays under
    // the car (which is then not its own caster).
    const Vec3 edge[] = {roof[0], roof[1], behind_edge};
    const auto with_edge = emergency_shadow_origin(edge);
    REQUIRE(with_edge);
    CHECK(lamp_in_shadow_reach(behind_edge, *with_edge));
    CHECK(stands_under(sphere, *with_edge));

    // Far behind: left out of the mean (it dragged the origin out of the car, so the car cast a
    // shadow of itself over the lit ground) and given no shadow.
    for (const Vec3 far : {Vec3{-287, 0, 120}, Vec3{-450, 0, 120}}) {
        const Vec3 lamps[] = {roof[0], roof[1], far};
        const auto origin = emergency_shadow_origin(lamps);
        REQUIRE(origin);
        CHECK(origin->x == doctest::Approx(only_roof->x));
        CHECK(origin->y == doctest::Approx(only_roof->y));
        CHECK(origin->z == doctest::Approx(only_roof->z));
        CHECK(stands_under(sphere, *origin));
        CHECK_FALSE(lamp_in_shadow_reach(far, *origin));
    }
    // The old mean over all three is not under the car: this was the bug.
    CHECK_FALSE(stands_under(sphere, {(20 + 20 - 450) / 3.0f, 0, 155}));

    CHECK(!emergency_shadow_origin({}).has_value());
}

TEST_CASE("emergency shadows: a lamp far from the vehicle leaves the baked origin and tiles alone") {
    const std::vector<model::Light> part{blue_lamp(1, {-100, 0, 150}), blue_lamp(2, {0, 0, 150}),
                                         blue_lamp(3, {100, 0, 150}), blue_lamp(4, {-450, 0, 150})};
    const PlacedLights placed[] = {{&part, Mat4{}}};
    LightLibrary lib;
    const auto set = lib.add(placed, kBox, textures);
    REQUIRE(set);
    CHECK(lib.set(*set).has_emergency);
    CHECK(std::abs(lib.set(*set).shadow_origin.x) < 30); // the old mean was at -112
    CHECK(lib.set(*set).shadow_origin.z > 150);

    // Two vehicles: each its own map, four distinct tiles inside the atlas.
    InstanceSet instances;
    LightFrameBuilder builder;
    EmergencyShadows shadows;
    LightSwitches a, b;
    a.groups = b.groups = kBlue;
    a.object = 5;
    b.object = 6;
    builder.begin(lib, nullptr, 1, 1.0 / 60, true);
    builder.set_shadow_casters(LightFrameBuilder::ShadowCasters::All);
    builder.add(*set, translation({0, 0, 0}), a);
    builder.add(*set, translation({600, 0, 0}), b);
    builder.end(kLightAllParts, true);
    const EmergencyShadowFrame& frame = shadows.prepare(instances, builder, {0, 0, 0}, 1);
    REQUIRE(frame.count == 8);
    for (const ShadowCandidate& c : builder.frame().shadow_candidates) {
        // Each vehicle's origin is above its own lamps, not dragged towards the far one.
        const float at = c.id == 5 ? 0.0f : 600.0f; // the vehicles stand at x = 0 and 600
        CHECK(std::abs(c.origin.x - at) < 30);
    }
    std::vector<std::pair<std::uint32_t, std::uint32_t>> tiles;
    for (std::uint32_t i = 0; i < frame.count; ++i) {
        const ShadowRender& r = frame.renders[i];
        CHECK(r.x + r.width <= kEmergencyAtlas);
        CHECK(r.y + r.height <= kEmergencyAtlas);
        tiles.push_back({r.x, r.y});
    }
    std::sort(tiles.begin(), tiles.end());
    CHECK(std::adjacent_find(tiles.begin(), tiles.end()) == tiles.end());
    const auto& objects = builder.frame().objects;
    REQUIRE(objects.size() == 2);
    CHECK(objects[0].shadow[3] != objects[1].shadow[3]);
    CHECK(objects[0].shadow[3] > 0);
    CHECK(objects[1].shadow[3] > 0);
}

TEST_CASE("emergency shadows: a vehicle never shadows its own lamps, what stands beside it does") {
    // A vehicle at (1000, 500) turned 90 degrees: its model's box is 300 long (x) and 130 wide.
    const Aabb model{{-160, -65, 0}, {140, 65, 150}};
    Mat3 turn;
    turn.m = {{{0, -1, 0}, {1, 0, 0}, {0, 0, 1}}}; // model x runs along world y
    const Mat4 placed = affine(turn, {1000, 500, 0});
    InstanceSet instances;
    const auto add = [&](Vec3 at, float radius) {
        return instances.add(0, translation(at), {{-radius, -radius, -radius}, {radius, radius, radius}}, 0,
                             Mobility::Dynamic);
    };
    add({1000, 500, 70}, 60);          // its body
    add({1000, 500 - 130, 60}, 40);    // the rear end (model x = -130), far from the point above its middle
    add({1000, 500 + 120, 60}, 40);    // the nose
    add({1000 + 200, 500, 60}, 60);    // another vehicle beside it
    add({1000 + 90, 500 - 100, 30}, 25); // a person 90 across (the box is 65 + 10), near the rear
    add({1000, 500, -5}, 5000);        // terrain under everything

    LightObjectGpu object;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            object.rows[r][c] = placed.m[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)];
        }
    }
    CullFilter filter;
    filter.shadow_casters = true;
    filter.min_radius = 20;
    filter.body = vehicle_body(object.rows, model);
    REQUIRE(filter.body);
    std::vector<float> taken; // the radii of what is let through
    instances.for_each(filter, [&](std::uint32_t, const GpuInstance&, const Vec4& sphere) { taken.push_back(sphere.w); });
    std::sort(taken.begin(), taken.end());
    // The neighbour (60), the person (25) and the terrain (5000); the body and both ends are its own.
    // An instance's sphere encloses its box, so its radius is the half-size times sqrt(3).
    REQUIRE(taken.size() == 3);
    const float k = std::sqrt(3.0f);
    CHECK(taken[0] == doctest::Approx(25 * k));
    CHECK(taken[1] == doctest::Approx(60 * k));
    CHECK(taken[2] == doctest::Approx(5000 * k));

    // A box nobody knows (a model without bounds) skips nothing.
    CHECK_FALSE(vehicle_body(object.rows, Aabb{{1, 1, 1}, {-1, -1, -1}}).has_value());
}

TEST_CASE("ray transfers follow vehicle IDs across rank changes and fade after movement") {
    const RaySource captured[] = {{{0, 0, 0}, 17}, {{5, 0, 0}, 18}, {{500, 0, 0}, 19}};
    CHECK(ray_link(captured, {{0, 0, 0}, 18}).x == 2);
    CHECK(ray_link(captured, {{0, 0, 0}, 20}) == Vec2{});
    CHECK(ray_link(captured, {{40, 0, 0}, 17}).y == 1);
    const auto moving = ray_link(captured, {{100, 0, 0}, 17});
    CHECK(moving.y > 0);
    CHECK(moving.y < 1);
    CHECK(ray_link(captured, {{140, 0, 0}, 17}) == Vec2{});
    CHECK(ray_link({}, {{0, 0, 0}, 17}) == Vec2{});
}
