// The light bake and frame records (render/lights): the flash curve, coronas first, polygon and
// quad triangles, blocks, culling and switches.

#include "oe/render/lights.hpp"

#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <optional>

using namespace oe;
using namespace oe::render;

namespace {

model::Light lamp(model::LightGroup group, Vec3 at, bool corona, std::uint32_t id = 1) {
    model::Light l;
    l.id = id;
    l.group = group;
    l.position = at;
    if (corona) {
        l.corona = model::Corona{"corona.tga", 20};
    }
    return l;
}

model::LitPolygon quad_polygon() {
    model::LitPolygon p;
    p.points = {{0, 0, 10}, {10, 0, 10}, {10, 10, 10}, {0, 10, 10}};
    return p;
}

const model::Image kWhite{2, 2, std::vector<std::uint8_t>(16, 255)};

const model::Image* textures(LightTextureKind, const std::string& name) {
    return name == "missing.tga" ? nullptr : &kWhite;
}

const Aabb kBox{{-200, -80, 0}, {200, 80, 150}};

} // namespace

TEST_CASE("light library: replacing a preview in place invalidates its GPU uploads") {
    std::optional<LightLibrary> preview;
    std::vector<model::Light> lamps{lamp(model::LightGroup::Blue, {0, 0, 10}, true)};
    const PlacedLights placed[] = {{&lamps, Mat4{}}};
    preview.emplace();
    REQUIRE(preview->add(placed, kBox, textures));
    const auto id = preview->id();
    const auto version = preview->version();

    lamps.front().position.z = 100;
    preview.emplace();
    REQUIRE(preview->add(placed, kBox, textures));
    CHECK(preview->version() == version);
    CHECK(preview->id() != id);

    const auto replacement = preview->id();
    REQUIRE(preview->add(placed, kBox, textures));
    CHECK(preview->id() == replacement);
    CHECK(preview->version() != version);
}

TEST_CASE("light flash: the legacy curve") {
    model::Flash f;
    CHECK(flash_level(f, 123) == 1); // steady
    f.rate_hz = 1.5f;                // flashfreq 3
    f.threshold = 0.95f;
    // Lit around the crest of the sine, a tenth of the cycle, dark for the second half.
    CHECK(flash_level(f, 0.25f / 1.5f) == 1);
    CHECK(flash_level(f, 0) == 0);
    CHECK(flash_level(f, 0.75f / 1.5f) == 0);
    int lit = 0;
    for (int i = 0; i < 1000; ++i) {
        lit += flash_level(f, static_cast<float>(i) / 1000.0f / 1.5f) > 0 ? 1 : 0;
    }
    CHECK(lit == doctest::Approx(101).epsilon(0.05));
    // Offset 1 of 2 units: half a cycle later.
    f.phase = 0.5f;
    CHECK(flash_level(f, 0.25f / 1.5f) == 0);
    CHECK(flash_level(f, 0.75f / 1.5f) == 1);
    // The smooth curve follows the sine.
    f.phase = 0;
    f.full = false;
    f.threshold = 0;
    CHECK(flash_level(f, 1.0f / 12.0f / 1.5f) == doctest::Approx(0.5).epsilon(0.01));
    // A flash shorter than a frame widens to one.
    f.full = true;
    f.threshold = 0.99999f;
    CHECK(flash_level(f, (0.25f + 0.004f) / 1.5f) == 0);
    CHECK(flash_level(f, (0.25f + 0.004f) / 1.5f, 1.0f / 60) == 1);
    // The clock wraps without a seam.
    f.threshold = 0.5f;
    for (const float t : {0.11f, 0.4f, 0.93f}) {
        CHECK(flash_level(f, t) == flash_level(f, t + kLightTimeWrap));
    }
}

TEST_CASE("light library: a stage wash keeps its polygon without adding a headlamp on the floor") {
    std::vector<model::Light> part{lamp(model::LightGroup::Head, {0, 0, 1}, false, 1)};
    auto wash = quad_polygon();
    wash.points = {{-500, -250, 1}, {500, -250, 1}, {500, 250, 1}, {-500, 250, 1}};
    part.front().polygons.push_back(wash);
    std::uint32_t sources = 0;
    std::uint32_t washes = 6;
    SUBCASE("floor overlay only") {}
    SUBCASE("one station light controls several vertical doors and a ceiling") {
        auto bay = quad_polygon();
        bay.points = {{280, -65, 200}, {280, -65, 0}, {280, 120, 0}, {280, 120, 200}};
        part.front().polygons.push_back(bay);
        for (auto& point : bay.points) point.y += 225;
        part.front().polygons.push_back(bay);
        washes = 18;
    }
    SUBCASE("a small lens still illuminates its surroundings") {
        part.front().polygons.front() = quad_polygon();
        sources = 1;
        washes = 0;
    }
    LightLibrary lib;
    const PlacedLights placed[] = {{&part, Mat4{}}};
    const auto set = lib.add(placed, kBox, textures, nullptr, {.scenery = true, .peak = std::nullopt});
    REQUIRE(set);
    CHECK(lib.set(*set).wash_count == washes);
    CHECK(lib.set(*set).emissive_count == (sources ? 6 : 0));
    CHECK(lib.set(*set).brighten_count == 6 * part.front().polygons.size());
    CHECK(lib.set(*set).surface_count == sources);
}

TEST_CASE("scenery: runway lenses emit independently of coronas but still obey their switches") {
    std::vector<model::Light> part{lamp(model::LightGroup::Head, {0, 0, 23}, true, 7)};
    auto panel = quad_polygon();
    panel.color = {255, 255, 0, 255};
    part.front().polygons.assign(7, panel);
    SUBCASE("Head with a corona") {}
    SUBCASE("Head without a corona") { part.front().corona.reset(); }
    SUBCASE("night-only Standard") {
        part.front().group = model::LightGroup::Standard;
        part.front().schedule = model::LightSchedule::Night;
    }
    LightLibrary lib;
    const PlacedLights placed[] = {{&part, Mat4{}}};
    const auto set = lib.add(placed, kBox, textures, nullptr, {.scenery = true, .peak = std::nullopt});
    REQUIRE(set);
    const auto& s = lib.set(*set);
    REQUIRE(s.emissive_count == 42);
    CHECK(s.brighten_count == s.emissive_count);
    CHECK(s.wash_count == 0);
    for (std::uint32_t i = 0; i < s.emissive_count; ++i) {
        const auto& v = lib.vertices()[s.brighten_first + i];
        CHECK(v.light == s.first_record);
        CHECK(v.color[0] == 255);
        CHECK(v.color[1] == 255);
        CHECK(v.color[2] == 0);
    }
    LightFrameBuilder builder;
    builder.begin(lib, nullptr, 1, 0, false);
    builder.add(*set, Mat4{}, {});
    CHECK(builder.end(kLightPolygons, true).draws.empty());
    builder.begin(lib, nullptr, 1, 0, true);
    LightSwitches on;
    on.groups = 1u << static_cast<unsigned>(model::LightGroup::Head);
    builder.add(*set, Mat4{}, on, true);
    const std::uint32_t disabled[] = {7};
    on.disabled = disabled;
    builder.add(*set, Mat4{}, on);
    const auto& frame = builder.end(kLightPolygons, true);
    REQUIRE(frame.objects.size() == 2);
    CHECK(frame.objects[0].disabled[0] == 0);
    CHECK(frame.objects[1].disabled[0] == 1);
}

TEST_CASE("scenery: overlays retain their maps and darken polygons do not emit") {
    std::vector<model::Light> part{lamp(model::LightGroup::Head, {}, false)};
    auto& polygons = part.front().polygons;
    polygons.assign(4, quad_polygon());
    polygons[0].blend = model::PolygonBlend::Darken;
    polygons[1].texture = "window.tga";
    polygons[2].blend = model::PolygonBlend::Glow;
    const PlacedLights placed[] = {{&part, Mat4{}}};
    LightLibrary lib;
    const auto set = lib.add(placed, kBox, textures, nullptr, {.scenery = true, .peak = std::nullopt});
    REQUIRE(set);
    const auto& s = lib.set(*set);
    REQUIRE(s.emissive_count == 6);
    REQUIRE(s.wash_count == 12);
    CHECK(s.brighten_count == 18);
    CHECK(s.darken_count == 6);
    CHECK(lib.vertices()[s.brighten_first + 6].layer != kNoLightTexture);
    CHECK(lib.vertices()[s.brighten_first + 12].layer != kNoLightTexture);
    const auto vehicle = lib.add(placed, kBox, textures);
    REQUIRE(vehicle);
    CHECK(lib.set(*vehicle).emissive_count == 0);
    CHECK(lib.set(*vehicle).wash_count == 0);
    CHECK(lib.set(*vehicle).brighten_count == 18);
}

TEST_CASE("scenery: traffic light polygons stay multiplicative so painted lenses keep their colour") {
    std::vector<model::Light> part{
        lamp(model::LightGroup::TrafficRed, {}, false, 1),
        lamp(model::LightGroup::TrafficYellow, {}, false, 2),
        lamp(model::LightGroup::TrafficGreen, {}, false, 3),
    };
    for (auto& l : part) {
        auto panel = quad_polygon();
        panel.color = {200, 200, 200, 255};
        l.polygons.push_back(panel);
    }
    const PlacedLights placed[] = {{&part, Mat4{}}};
    LightLibrary lib;
    const auto set = lib.add(placed, kBox, textures, nullptr, {.scenery = true, .peak = std::nullopt});
    REQUIRE(set);
    const auto& s = lib.set(*set);
    CHECK(s.emissive_count == 0);
    CHECK(s.brighten_count == 18);
    CHECK(s.wash_count == 18);
}

TEST_CASE("light library: coronas first, triangles, textures and bounds") {
    std::vector<model::Light> part;
    part.push_back(lamp(model::LightGroup::Brake, {-190, 30, 60}, false, 5));
    part.back().polygons.push_back(quad_polygon());
    part.push_back(lamp(model::LightGroup::Blue, {0, 40, 145}, true, 7));
    model::GroundGlow glow;
    glow.corners = {Vec3{-500, -500, 0}, {500, -500, 0}, {500, 500, 0}, {-500, 500, 0}};
    glow.texture = "circle.tga";
    part.back().glow = glow;
    part.push_back(lamp(model::LightGroup::Head, {190, 40, 40}, true, 9));
    part.push_back(lamp(model::LightGroup::Standard, {0, 0, 0}, false, 10)); // nothing to draw
    part.push_back(lamp(model::LightGroup::Special, {0, 0, 0}, true, 11));
    part.back().corona->texture = "missing.tga"; // not drawn

    LightLibrary lib;
    const PlacedLights placed[] = {{&part, translation({0, 0, 5})}};
    const auto set = lib.add(placed, kBox, textures);
    REQUIRE(set);
    const LightSetRange& s = lib.set(*set);
    CHECK(s.record_count == 3);
    CHECK(s.corona_count == 2);
    CHECK(s.ids == std::vector<std::uint32_t>{7, 9, 5});
    CHECK(s.brighten_count == 6);
    CHECK(s.glow_count == 6);
    CHECK(s.darken_count == 0);
    CHECK(s.radius > 600);
    CHECK_FALSE(s.always_lit);
    CHECK(lib.corona_images().size() == 1);
    CHECK(lib.lightmap_images().size() == 1);
    CHECK(lib.corona_images()[0].width == kCoronaTextureSize);
    CHECK(lib.records()[0].position[2] == 150); // the part's transform
    CHECK(lib.records()[0].facing_weight == 0); // a roof lamp shows all round
    CHECK(lib.records()[1].facing[0] == 1);     // a head lamp looks forward
    CHECK(lib.records()[1].facing_weight > 0.9f);
    for (std::size_t i = s.brighten_first; i < s.brighten_first + s.brighten_count; ++i) {
        CHECK(lib.vertices()[i].light == 2);
    }

    // Nothing to draw: no set.
    std::vector<model::Light> dark{lamp(model::LightGroup::Standard, {0, 0, 0}, false)};
    const PlacedLights none[] = {{&dark, Mat4{}}};
    CHECK_FALSE(lib.add(none, kBox, textures));
}

TEST_CASE("scenery: a lit cap follows the tip of a peaked marker without lifting unrelated panels") {
    std::vector<model::Light> part{lamp(model::LightGroup::Head, {0, 0, 22}, true)};
    auto& ring = part.front().polygons.emplace_back().points;
    ring = {{-4, 6, 23}, {-8, 0, 23}, {-4, -6, 23}, {4, -6, 23}, {8, 0, 23}, {4, 6, 23}};
    Vec3 tip{0, 0, 27};
    bool fitted = true;
    SUBCASE("a shallow peak within the rim") {}
    SUBCASE("opposite winding") { std::reverse(ring.begin(), ring.end()); }
    SUBCASE("nearby tip outside the panel") {
        tip.x = 10;
        fitted = false;
    }
    SUBCASE("unrelated high point") {
        tip.z = 40;
        fitted = false;
    }
    LightLibrary lib;
    const PlacedLights placed[] = {{&part, Mat4{}}};
    const auto set = lib.add(placed, kBox, textures, nullptr, {.scenery = true, .peak = tip});
    REQUIRE(set);
    const auto& s = lib.set(*set);
    REQUIRE(s.emissive_count == (fitted ? 18 : 12));
    for (std::uint32_t i = 0; i < s.emissive_count; ++i) {
        CHECK(lib.vertices()[s.brighten_first + i].position[2] == (fitted && i % 3 == 0 ? 27 : 23));
    }
}

TEST_CASE("light library: only bright blue-light polygons form the emissive prefix on vehicles") {
    std::vector<model::Light> lamps{lamp(model::LightGroup::Brake, {}, false, 1),
                                    lamp(model::LightGroup::Blue, {}, false, 2)};
    lamps[0].polygons.push_back(quad_polygon());
    lamps[1].polygons.push_back(quad_polygon());
    lamps[1].polygons.push_back(quad_polygon());
    lamps[1].polygons.back().blend = model::PolygonBlend::Darken;
    LightLibrary lib;
    const PlacedLights placed[] = {{&lamps, Mat4{}}};
    const auto set = lib.add(placed, kBox, textures);
    REQUIRE(set);
    const auto& s = lib.set(*set);
    REQUIRE(s.brighten_count == 12);
    REQUIRE(s.emissive_count == 6);
    REQUIRE(s.darken_count == 6);
    CHECK(s.ids[lib.vertices()[s.brighten_first].light] == 2);
    CHECK(s.ids[lib.vertices()[s.brighten_first + s.emissive_count].light] == 1);
    CHECK(s.ids[lib.vertices()[s.darken_first].light] == 2);
}

TEST_CASE("light polygons follow a recessed edge on a vertical lens in either winding") {
    std::vector<model::Light> lamps{lamp(model::LightGroup::Blue, {}, false)};
    auto& points = lamps.front().polygons.emplace_back().points;
    points = {{0, 5, 4}, {2, 5, 3}, {4, 5, 3}, {6, 5, 4}, {6, 5, 0}, {0, 5, 0}};
    SUBCASE("opposite winding with the first point repeated") {
        std::reverse(points.begin() + 1, points.end());
        points.push_back(points.front());
    }
    LightLibrary lib;
    const PlacedLights placed[] = {{&lamps, Mat4{}}};
    const auto set = lib.add(placed, kBox, textures);
    REQUIRE(set);
    const auto& range = lib.set(*set);
    REQUIRE(range.emissive_count == 12);
    // A fan crosses the recess and draws the outside wedge twice. Absolute area counts both.
    float area = 0;
    for (std::size_t i = range.brighten_first; i < range.brighten_first + range.emissive_count; i += 3) {
        const auto* a = lib.vertices()[i].position;
        const auto* b = lib.vertices()[i + 1].position;
        const auto* c = lib.vertices()[i + 2].position;
        area += std::abs((b[0] - a[0]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[0] - a[0])) / 2;
    }
    CHECK(area == doctest::Approx(20));
}

TEST_CASE("light frame: records, blocks, switches and culling") {
    std::vector<model::Light> part;
    for (std::uint32_t i = 0; i < kLightBlock + 3; ++i) {
        part.push_back(lamp(model::LightGroup::Blue, {static_cast<float>(i), 0, 0}, true, i));
    }
    part[2].states = 3;
    LightLibrary lib;
    const PlacedLights placed[] = {{&part, Mat4{}}};
    const auto set = lib.add(placed, kBox, textures);
    REQUIRE(set);

    LightFrameBuilder builder;
    LightSwitches on;
    on.groups = 1u << static_cast<unsigned>(model::LightGroup::Blue);
    on.since[static_cast<std::size_t>(model::LightGroup::Blue)] = 2000.5;
    const std::uint32_t off[] = {1, 17};
    LightSwitches dim = on;
    dim.disabled = off;
    dim.burn_state = 4;

    builder.begin(lib, nullptr, 3000, 0, false);
    builder.add(*set, translation({100, 0, 0}), on);
    builder.add(*set, Mat4{}, LightSwitches{}); // nothing on: skipped
    builder.add(*set, Mat4{}, dim);
    const LightFrame& f = builder.end();
    REQUIRE(f.objects.size() == 2);
    CHECK(f.draws.size() == 1);
    CHECK(f.draws[0].count == 2);
    CHECK(f.blocks.size() == 4);
    CHECK(f.blocks[1].count == 3);
    CHECK(f.time == doctest::Approx(3000 - 2 * kLightTimeWrap));
    CHECK(f.objects[0].since[static_cast<std::size_t>(model::LightGroup::Blue)] ==
          doctest::Approx(2000.5 - kLightTimeWrap));
    CHECK(f.objects[0].rows[0][3] == 100);
    CHECK(f.objects[0].disabled[0] == 0);
    CHECK(f.objects[1].disabled[0] == ((1u << 1) | (1u << 2) | (1u << 17)));

    // A frustum looking away drops the object.
    const Mat4 view = look_at({0, -2000, 0}, {0, -4000, 0}, {0, 0, 1});
    const Frustum frustum = frustum_from(perspective_reverse_z(1.0f, 1.0f, 1.0f) * view);
    builder.begin(lib, &frustum, 0, 0, false);
    builder.add(*set, Mat4{}, on);
    CHECK(builder.end().empty());
}

TEST_CASE("LightFrameBuilder carries the flash speed to the frame") {
    LightLibrary lib;
    LightFrameBuilder builder;
    builder.begin(lib, nullptr, 1.0, 0.016, true);
    CHECK(builder.end().flash_speed == doctest::Approx(1.0f));
    builder.begin(lib, nullptr, 1.0, 0.016, true);
    builder.set_flash_speed(2.5f);
    CHECK(builder.end().flash_speed == doctest::Approx(2.5f));
}

TEST_CASE("surface lights: switched lamps merge by pattern, static lamps keep their quads") {
    const auto quad = [](model::Light& l, Vec3 centre, float half) {
        model::GroundGlow g;
        g.corners = {Vec3{centre.x - half, centre.y - half, 0}, Vec3{centre.x + half, centre.y - half, 0},
                     Vec3{centre.x + half, centre.y + half, 0}, Vec3{centre.x - half, centre.y + half, 0}};
        g.texture = "glow.tga";
        g.color = {255, 255, 255, 255};
        l.glow = g;
    };
    std::vector<model::Light> lamps;
    // Two blue lamps of one pattern on a roof bar, a third that flashes in turn.
    lamps.push_back(lamp(model::LightGroup::Blue, {0, -20, 140}, true, 1));
    lamps.push_back(lamp(model::LightGroup::Blue, {0, 20, 140}, true, 2));
    lamps.push_back(lamp(model::LightGroup::Blue, {0, 25, 140}, true, 3));
    for (auto& l : lamps) {
        l.flash.rate_hz = 2;
        l.flash.threshold = 0.5f;
        quad(l, {0, 0, 0}, 300); // around the vehicle
    }
    lamps[2].flash.phase = 0.5f;
    // A headlight whose quad lies ahead, and a steady window.
    lamps.push_back(lamp(model::LightGroup::Head, {190, 50, 60}, true, 4));
    quad(lamps.back(), {600, 50, 0}, 150);
    lamps.push_back(lamp(model::LightGroup::Standard, {0, 0, 100}, false, 5));
    quad(lamps.back(), {0, 0, 0}, 100);

    LightLibrary library;
    const PlacedLights placed{&lamps, Mat4{}};
    const auto set = library.add({&placed, 1}, kBox, textures);
    REQUIRE(set);
    const LightSetRange& s = library.set(*set);
    CHECK(s.glow_count == 5 * 6);
    CHECK(s.glow_kept == 6); // the window's
    CHECK(s.glow_head == 6); // the headlight's, for Headlights::Original
    REQUIRE(s.surface_count == 4 + 3); // and a light of each blue quad
    int directed = 0, round = 0;
    for (std::uint32_t i = 0; i < 4; ++i) {
        const SurfaceLightGpu& l = library.surfaces()[s.surface_first + i];
        CHECK(l.range >= 3 * kUnitsPerMetre);
        CHECK(l.record >= s.first_record);
        CHECK((l.record & 0xffffffu) < s.first_record + s.record_count); // the shape is above
        if (l.cone_cos > -1.5f) {
            ++directed;
            CHECK(l.direction[0] > 0.9f); // forwards and level
            CHECK(l.direction[2] == 0);
        } else {
            ++round;
            CHECK(l.color[2] > l.color[0]); // blue although the quad is white
        }
    }
    CHECK(directed == 2); // a left and a right headlight
    CHECK(round == 2);

    // In the better look the frame carries the surface lights and only the static quads.
    LightFrameBuilder builder;
    LightSwitches on;
    on.groups = (1u << static_cast<unsigned>(model::LightGroup::Blue));
    builder.begin(library, nullptr, 0, 0, false);
    builder.add(*set, Mat4{}, on);
    const LightFrame& better = builder.end(kLightAllParts, true);
    REQUIRE(better.surface_lights.size() == 4);
    for (unsigned i = 0; i < 4; ++i) {
        CHECK(better.surface_lights[i].object == 0);
        CHECK(better.surface_lights[i].surface == library.set(*set).surface_first + i);
    }
    CHECK(better.radiation_vertices == 6);
    // With the light maps: the window's quad and the three blue ones, computed headlights only.
    builder.begin(library, nullptr, 0, 0, false);
    builder.set_original_vehicle_lights(true);
    builder.add(*set, Mat4{}, on);
    const LightFrame& mapped = builder.end(kLightAllParts, true);
    CHECK(mapped.radiation_vertices == 6); // the window's
    // The two headlights and a light per blue quad.
    REQUIRE(mapped.surface_lights.size() == 5);
    CHECK((library.surfaces()[mapped.surface_lights.back().surface].record >> 24 & 15u) == kQuadShape);
    builder.begin(library, nullptr, 0, 0, false);
    builder.add(*set, Mat4{}, on);
    const LightFrame& legacy = builder.end();
    CHECK(legacy.surface_lights.empty());
    CHECK(legacy.radiation_vertices == 5 * 6);

    // Far away the vehicle keeps two, then none.
    const auto count_at = [&](float distance) {
        builder.begin(library, nullptr, 0, 0, false);
        builder.set_view({distance, 0, 0}, 1000);
        builder.add(*set, Mat4{}, on);
        return builder.end(kLightAllParts, true).surface_lights.size();
    };
    CHECK(count_at(2000) == 4);
    CHECK(count_at(25000) == 2);
    CHECK(count_at(100000) == 0);
}

namespace {

struct Baked {
    std::vector<SurfaceLightGpu> beams, others;
};

Baked bake(const std::vector<model::Light>& lamps) {
    LightLibrary library;
    const PlacedLights placed{&lamps, Mat4{}};
    const auto set = library.add({&placed, 1}, kBox, textures);
    REQUIRE(set);
    Baked out;
    const LightSetRange& s = library.set(*set);
    for (std::uint32_t i = 0; i < s.surface_count; ++i) {
        const SurfaceLightGpu& l = library.surfaces()[s.surface_first + i];
        (l.cone_cos > -1.5f ? out.beams : out.others).push_back(l);
    }
    std::sort(out.beams.begin(), out.beams.end(),
              [](const auto& a, const auto& b) { return a.position[1] < b.position[1]; });
    return out;
}

model::GroundGlow head_quad(float near, float far, float half) {
    model::GroundGlow beam;
    beam.corners = {Vec3{near, -half, 0}, Vec3{far, -half, 0}, Vec3{far, half, 0}, Vec3{near, half, 0}};
    beam.texture = "glow.tga";
    beam.color = {255, 255, 255, 255};
    return beam;
}

model::Light polygon_lamp(Vec3 at, model::Color8 color, std::uint32_t id) {
    model::Light l = lamp(model::LightGroup::Head, {0, 0, 0}, false, id);
    model::LitPolygon p;
    p.points = {at + Vec3{0, -4, -3}, at + Vec3{0, 4, -3}, at + Vec3{0, 4, 3}, at + Vec3{0, -4, 3}};
    p.color = color;
    l.polygons.push_back(p);
    return l;
}

} // namespace

TEST_CASE("surface lights: a beam stored at the vehicle's centre becomes two headlights") {
    // The base game's way: the quad on an entry at the origin, the lamps as entries of their own,
    // red tail lights given only by their polygons.
    std::vector<model::Light> lamps;
    lamps.push_back(lamp(model::LightGroup::Head, {0, 0, 0}, false, 1));
    lamps.back().glow = head_quad(25, 745, 200);
    lamps.push_back(lamp(model::LightGroup::Head, {92, -26, 28}, true, 2));
    lamps.push_back(lamp(model::LightGroup::Head, {92, 26, 28}, true, 3));
    lamps.push_back(polygon_lamp({-98, -30, 36}, {220, 0, 0, 255}, 4));
    lamps.push_back(polygon_lamp({-98, 30, 36}, {220, 0, 0, 255}, 5));
    const Baked b = bake(lamps);
    REQUIRE(b.beams.size() == 2);
    for (std::size_t i = 0; i < 2; ++i) {
        CHECK(b.beams[i].position[0] == doctest::Approx(104)); // a little ahead of the lamps
        CHECK(b.beams[i].position[1] == doctest::Approx(i == 0 ? -26 : 26));
        CHECK(b.beams[i].position[2] == doctest::Approx(28));
        CHECK(b.beams[i].direction[0] > 0.99f);
    }
    REQUIRE(b.others.size() == 1); // the two tail lights are close together
    CHECK(b.others[0].position[0] == doctest::Approx(-110));
    CHECK(b.others[0].color[0] > 1000);
    CHECK(b.others[0].color[0] > 5 * b.others[0].color[2]);
}

TEST_CASE("surface lights: a quad on one headlamp lights from both") {
    // Most mod vehicles: one lamp carries the quad of the pair.
    std::vector<model::Light> lamps;
    lamps.push_back(lamp(model::LightGroup::Head, {133, -42, 47}, true, 1));
    lamps.back().glow = head_quad(46, 800, 240);
    lamps.push_back(lamp(model::LightGroup::Head, {133, 42, 47}, true, 2));
    const Baked b = bake(lamps);
    REQUIRE(b.beams.size() == 2);
    CHECK(b.others.empty());
    CHECK(b.beams[0].position[1] == doctest::Approx(-42));
    CHECK(b.beams[1].position[1] == doctest::Approx(42));
    CHECK(b.beams[0].color[0] == doctest::Approx(b.beams[1].color[0]));

    // A quad that reaches back under the vehicle still points ahead.
    lamps.front().glow = head_quad(-90, 620, 400);
    const Baked under = bake(lamps);
    CHECK(under.beams.size() == 2);
    CHECK(under.others.empty());

    // Both have one: still two.
    lamps.back().glow = head_quad(46, 800, 240);
    CHECK(bake(lamps).beams.size() == 2);
}

TEST_CASE("surface lights: marker lamps neither pull the headlights in nor light the road") {
    std::vector<model::Light> lamps;
    lamps.push_back(lamp(model::LightGroup::Head, {0, 0, 0}, false, 1));
    lamps.back().glow = head_quad(136, 620, 213);
    std::uint32_t id = 2;
    for (const float y : {-1.0f, 1.0f}) {
        lamps.push_back(lamp(model::LightGroup::Head, {136, 34 * y, 48}, true, id++));
        for (const float x : {31.0f, -20.0f, -60.0f}) {
            lamps.push_back(lamp(model::LightGroup::Head, {x, 49 * y, 35}, true, id++));
        }
    }
    const Baked b = bake(lamps);
    REQUIRE(b.beams.size() == 2);
    CHECK(b.others.empty());
    CHECK(b.beams[0].position[0] == doctest::Approx(148));
    CHECK(b.beams[0].position[1] == doctest::Approx(-34));
}

TEST_CASE("surface lights: a beam without lamps starts at the bumper") {
    std::vector<model::Light> lamps{lamp(model::LightGroup::Head, {0, 0, 0}, false, 1)};
    lamps.back().glow = head_quad(25, 745, 200);
    const Baked b = bake(lamps);
    REQUIRE(b.beams.size() == 2);
    CHECK(b.beams[0].position[0] == doctest::Approx(kBox.max.x + 12));
    CHECK(b.beams[0].position[1] == doctest::Approx(-52));
}

TEST_CASE("surface lights: a glow stored at the vehicle's centre comes from its lamps or the roof") {
    std::vector<model::Light> lamps{lamp(model::LightGroup::Blue, {0, 0, 0}, false, 1)};
    lamps.back().glow = head_quad(-300, 300, 300);
    Baked b = bake(lamps);
    REQUIRE(b.others.size() == 1);
    CHECK(b.others[0].position[2] == doctest::Approx(kBox.max.z));
    lamps.push_back(lamp(model::LightGroup::Blue, {60, 0, 120}, true, 2));
    b = bake(lamps);
    for (const SurfaceLightGpu& l : b.others) {
        CHECK(l.position[0] == doctest::Approx(60));
        CHECK(l.position[2] == doctest::Approx(120));
    }
}

TEST_CASE("light library: the sidecar hides legacy lamps, but not a light that took one over") {
    std::vector<model::Light> part{lamp(model::LightGroup::Blue, {0, 40, 145}, true, 7),
                                   lamp(model::LightGroup::Blue, {0, -40, 145}, true, 8),
                                   lamp(model::LightGroup::Brake, {-190, 30, 60}, false, 5)};
    part.back().polygons.push_back(quad_polygon());
    const PlacedLights placed[] = {{&part, Mat4{}}};

    model::LightSetup setup;
    setup.hidden = {7, 5, 99}; // 99: no such lamp
    LightLibrary lib;
    const auto set = lib.add(placed, kBox, textures, &setup);
    REQUIRE(set);
    CHECK(lib.set(*set).ids == std::vector<std::uint32_t>{8});
    CHECK(lib.set(*set).brighten_count == 0); // the brake lamp's polygon went with it

    setup.lights.push_back({});
    setup.lights.back().id = "taken";
    setup.lights.back().legacy = {7};
    LightLibrary other;
    const auto with = other.add(placed, kBox, textures, &setup);
    REQUIRE(with);
    CHECK(other.set(*with).ids == std::vector<std::uint32_t>{7, 8});

    setup.lights.clear();
    setup.hidden = {7, 8, 5};
    LightLibrary none;
    CHECK_FALSE(none.add(placed, kBox, textures, &setup)); // nothing left to draw
}
