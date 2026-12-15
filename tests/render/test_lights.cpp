// The light bake and frame records (render/lights): the flash curve, coronas first, polygon and
// quad triangles, blocks, culling and switches.

#include "oe/render/lights.hpp"

#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <cmath>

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
    CHECK(lib.records()[0].facing_weight == 0);  // a roof lamp shows all round
    CHECK(lib.records()[1].facing[0] == 1);      // a head lamp looks forward
    CHECK(lib.records()[1].facing_weight > 0.9f);
    for (std::size_t i = s.brighten_first; i < s.brighten_first + s.brighten_count; ++i) {
        CHECK(lib.vertices()[i].light == 2);
    }

    // Nothing to draw: no set.
    std::vector<model::Light> dark{lamp(model::LightGroup::Standard, {0, 0, 0}, false)};
    const PlacedLights none[] = {{&dark, Mat4{}}};
    CHECK_FALSE(lib.add(none, kBox, textures));
}

TEST_CASE("light frame: records, blocks, switches and culling") {
    std::vector<model::Light> part;
    for (std::uint32_t i = 0; i < kLightBlock + 3; ++i) {
        part.push_back(lamp(model::LightGroup::Blue, {static_cast<float>(i), 0, 0}, true, i));
    }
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
    CHECK(f.objects[1].disabled[0] == ((1u << 1) | (1u << 17)));

    // A frustum looking away drops the object.
    const Mat4 view = look_at({0, -2000, 0}, {0, -4000, 0}, {0, 0, 1});
    const Frustum frustum = frustum_from(perspective_reverse_z(1.0f, 1.0f, 1.0f) * view);
    builder.begin(lib, &frustum, 0, 0, false);
    builder.add(*set, Mat4{}, on);
    CHECK(builder.end().empty());
}

TEST_CASE("LightFrameBuilder options propagate to LightFrame") {
    oe::render::LightLibrary lib;
    oe::render::LightFrameBuilder builder;
    builder.begin(lib, nullptr, 1.0, 0.016, true);
    const oe::render::LightFrame& defaults = builder.end();
    CHECK(defaults.draw_coronas);
    CHECK(defaults.draw_polygons);
    CHECK(defaults.draw_radiation);
    CHECK(defaults.flash_speed == doctest::Approx(1.0f));

    builder.set_options(false, true, false, 2.5f);
    const oe::render::LightFrame& custom = builder.end();
    CHECK_FALSE(custom.draw_coronas);
    CHECK(custom.draw_polygons);
    CHECK_FALSE(custom.draw_radiation);
    CHECK(custom.flash_speed == doctest::Approx(2.5f));
}
