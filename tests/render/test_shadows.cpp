#include "oe/render/instances.hpp"
#include "oe/render/math.hpp"
#include "oe/render/shadows.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace oe;
using render::operator*;
using render::operator+;
using render::operator-;

namespace {

const Aabb kUnit{{-1, -1, -1}, {1, 1, 1}};

// A small configuration so that tests see every case quickly.
render::ShadowConfig small_config() {
    render::ShadowConfig c;
    c.resolution = 64;
    c.levels = 3;
    c.tiles = 4;
    c.level0_extent = 400; // tiles of 100, 200, 400 units
    c.tile_budget = 1000;
    c.min_caster_texels = 0;
    c.sun_step_degrees = 1;
    c.fade_seconds = 0.5f;
    c.texels_per_pixel = 1;
    return c;
}

render::ShadowView view_at(Vec3 focus, Vec3 sun = {0, 0, -1}) {
    render::ShadowView v;
    v.sun_direction = sun;
    v.eye = focus + Vec3{0, 0, 100};
    v.focus = focus;
    v.pixel_angle = 1e-6f; // every level is fine enough
    v.near_distance = 1;
    v.dt = 1.0 / 60;
    return v;
}

std::uint32_t count_tiles(const render::ShadowFrame& f, render::ShadowRender::Target target) {
    std::uint32_t n = 0;
    for (std::size_t i = 0; i < f.render_count; ++i) {
        if (f.renders[i].target == target) {
            n += f.renders[i].width * f.renders[i].height;
        }
    }
    return n;
}

} // namespace

TEST_CASE("light basis is orthonormal and follows the light") {
    for (const Vec3 d : {Vec3{-0.4f, -0.3f, -0.85f}, Vec3{0, 0, -1}, Vec3{1, 0, -0.01f}, Vec3{0, 0, 1}}) {
        const auto b = render::light_basis(d);
        CHECK(render::length(b.right) == doctest::Approx(1));
        CHECK(render::length(b.up) == doctest::Approx(1));
        CHECK(render::length(b.forward) == doctest::Approx(1));
        CHECK(render::dot(b.right, b.up) == doctest::Approx(0).epsilon(1e-5));
        CHECK(render::dot(b.right, b.forward) == doctest::Approx(0).epsilon(1e-5));
        CHECK(render::dot(b.up, b.forward) == doctest::Approx(0).epsilon(1e-5));
        CHECK(render::dot(b.forward, render::normalize(d)) == doctest::Approx(1));
    }
}

TEST_CASE("sun directions are quantized to steps") {
    const Vec3 d = render::normalize({-0.4f, -0.3f, -0.85f});
    const Vec3 q = render::quantize_direction(d, 1);
    CHECK(render::length(q) == doctest::Approx(1));
    CHECK(std::acos(std::min(1.0f, render::dot(q, d))) < 1.0f * 3.1416f / 180); // within a step
    // A tiny move keeps the same quantized direction; a step's worth changes it.
    const Vec3 nudged = render::normalize(d + Vec3{0.0005f, 0, 0});
    CHECK(render::quantize_direction(nudged, 1) == q);
    const Vec3 moved = render::normalize(d + Vec3{0.05f, 0, 0});
    CHECK_FALSE(render::quantize_direction(moved, 1) == q);
}

TEST_CASE("instance sets keep static and dynamic instances apart") {
    render::InstanceSet set;
    set.add(5, render::translation({0, 0, 0}), kUnit, 0, render::Mobility::Dynamic);
    set.add(9, render::translation({1, 0, 0}), kUnit);
    set.add(2, render::translation({2, 0, 0}), kUnit, 0, render::Mobility::Static, false);
    set.add(1, render::translation({3, 0, 0}), Aabb{{-10, -10, -10}, {10, 10, 10}}, 0,
            render::Mobility::Dynamic);
    CHECK(set.dynamic_count() == 2);

    std::vector<Vec4> changes;
    CHECK(set.take_static_changes(changes));
    CHECK(changes.size() == 1); // only the static shadow caster
    changes.clear();
    CHECK(set.take_static_changes(changes));
    CHECK(changes.empty());

    render::Frustum all{};
    for (auto& p : all.planes) {
        p = {0, 0, 0, 1};
    }
    render::DrawList list;
    set.cull(all, list);
    CHECK(list.instances.size() == 4);

    render::CullFilter statics;
    statics.dynamics = false;
    set.cull(all, list, statics);
    REQUIRE(list.ranges.size() == 2);
    CHECK(list.ranges[0].mesh == 2);
    CHECK(list.ranges[1].mesh == 9);

    render::CullFilter casters;
    casters.statics = false;
    casters.shadow_casters = true;
    casters.min_radius = 5;
    render::AxisRange range;
    range.axis = {1, 0, 0};
    set.cull(all, list, casters, &range);
    REQUIRE(list.ranges.size() == 1);
    CHECK(list.ranges[0].mesh == 1); // the small dynamic one is below the size limit
    CHECK(range.min == doctest::Approx(3 - std::sqrt(300.0f)));
    CHECK(range.max == doctest::Approx(3 + std::sqrt(300.0f)));

    // Moving a static caster records its old and new place; adding a dynamic one records nothing.
    set.add(3, render::translation({4, 0, 0}), kUnit, 0, render::Mobility::Dynamic);
    const auto id = set.add(4, render::translation({5, 0, 0}), kUnit);
    changes.clear();
    set.take_static_changes(changes);
    CHECK(changes.size() == 1);
    changes.clear();
    set.set_transform(id, render::translation({50, 0, 0}));
    set.take_static_changes(changes);
    REQUIRE(changes.size() == 2);
    CHECK(changes[0].x == doctest::Approx(5));
    CHECK(changes[1].x == doctest::Approx(50));
    set.cull(all, list, statics);
    CHECK(list.instances.size() == 3);
}

TEST_CASE("the shadow cache bakes every tile once, coarse levels first, then stays idle") {
    render::InstanceSet instances;
    instances.add(1, render::translation({0, 0, 0}), kUnit);
    render::SunShadows shadows;
    auto config = small_config();
    config.tile_budget = 20;
    shadows.configure(config);
    shadows.set_world_bounds({{-1000, -1000, -10}, {1000, 1000, 100}});
    render::ShadowFrame frame;

    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    CHECK(frame.stats.cache_tiles == 20);
    REQUIRE(frame.render_count > 0);
    CHECK(frame.renders[0].level == 2); // coarsest first
    std::uint32_t frames = 1;
    while (shadows.missing_tiles(shadows.current_set()) > 0 && frames < 100) {
        shadows.prepare(view_at({0, 0, 0}), instances, frame);
        CHECK(frame.stats.cache_tiles <= 20);
        ++frames;
    }
    CHECK(frames == 3); // 3 levels x 16 tiles, 20 per frame
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    CHECK(frame.stats.cache_tiles == 0);
    CHECK(frame.render_count == 0); // no dynamic casters either
}

TEST_CASE("cache rectangles map world points to the texels the shader samples") {
    render::InstanceSet instances;
    render::SunShadows shadows;
    auto config = small_config();
    shadows.configure(config);
    shadows.set_world_bounds({{-1000, -1000, -10}, {1000, 1000, 100}});
    render::ShadowFrame frame;
    const Vec3 sun = render::normalize({-0.4f, -0.3f, -0.85f});
    shadows.prepare(view_at({130, -70, 0}, sun), instances, frame);
    REQUIRE(frame.render_count > 0);
    const std::uint32_t set = frame.current_set;
    int checked = 0;
    for (std::size_t i = 0; i < frame.render_count; ++i) {
        const auto& r = frame.renders[i];
        const float texel = config.texel(r.level);
        // Points spread over the rectangle's world area: invert the projection's x/y
        // by sampling clip space, then compare with fract(light / extent) * resolution.
        for (float fx : {0.1f, 0.53f, 0.93f}) { // not on texel edges
            for (float fy : {0.07f, 0.47f, 0.9f}) {
                // A world point whose light-space position is at (fx, fy) of the rectangle:
                // solve with the basis (light space is orthonormal).
                const auto& m = r.view_projection.m;
                const auto b = render::light_basis(shadows.set_sun(set));
                // ndc x = a * (right . p) + c0  ->  right . p = (ndc - c0) / a
                const float ndc_x = fx * 2 - 1, ndc_y = 1 - fy * 2;
                const float a = render::length({m[0][0], m[0][1], m[0][2]});
                const float bb = -render::length({m[1][0], m[1][1], m[1][2]});
                const float lx = (ndc_x - m[0][3]) / a, ly = (ndc_y - m[1][3]) / bb;
                const Vec3 p = b.right * lx + b.up * ly + b.forward * 5.0f;
                const Vec3 l = shadows.to_light(set, p);
                CHECK(l.x == doctest::Approx(lx).epsilon(1e-4));
                const auto res = static_cast<float>(config.resolution);
                const float u = l.x / config.extent(r.level), v = l.y / config.extent(r.level);
                const float col = (u - std::floor(u)) * res, row = (v - std::floor(v)) * res;
                const float vx = static_cast<float>(r.x) + fx * static_cast<float>(r.width);
                const float vy = static_cast<float>(r.y) + fy * static_cast<float>(r.height);
                CHECK(std::floor(col) == doctest::Approx(std::floor(vx)));
                CHECK(std::floor(row) == doctest::Approx(std::floor(vy)));
                // The point is in a tile that the uniforms mark valid.
                const auto t = static_cast<std::int32_t>(config.tiles);
                const auto wx = static_cast<std::int32_t>(std::floor(l.x / config.tile_size(r.level)));
                const auto wy = static_cast<std::int32_t>(std::floor(l.y / config.tile_size(r.level)));
                CHECK(shadows.tile_valid(set, r.level, wx, wy));
                const auto bit = static_cast<std::uint32_t>(((wy % t + t) % t) * t + ((wx % t + t) % t));
                const auto mask = frame.uniforms.sets[0].tiles[r.level];
                CHECK(((bit < 32 ? mask[0] >> bit : mask[1] >> (bit - 32)) & 1u) == 1u);
                (void)texel;
                ++checked;
            }
        }
    }
    CHECK(checked > 0);
}

TEST_CASE("moving the focus renders only the tiles that come into view") {
    render::InstanceSet instances;
    render::SunShadows shadows;
    const auto config = small_config();
    shadows.configure(config);
    shadows.set_world_bounds({{-5000, -5000, -10}, {5000, 5000, 100}});
    render::ShadowFrame frame;
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    CHECK(shadows.missing_tiles(0) == 0);

    // Less than 3/4 of a level-0 tile: the windows stay.
    shadows.prepare(view_at({60, 0, 0}), instances, frame);
    CHECK(frame.stats.cache_tiles == 0);
    // One and a bit tiles of level 0 along x: one new column of level 0 (4 tiles),
    // the coarser levels stay.
    const auto before = shadows.window(0, 0);
    shadows.prepare(view_at({130, 0, 0}), instances, frame);
    const auto after = shadows.window(0, 0);
    CHECK(after.x != before.x);
    CHECK(after.y == before.y);
    const std::uint32_t moved = static_cast<std::uint32_t>(std::abs(after.x - before.x));
    CHECK(frame.stats.cache_tiles == moved * config.tiles);
    for (std::size_t i = 0; i < frame.render_count; ++i) {
        CHECK(frame.renders[i].level == 0);
    }
    // Going back reuses nothing that was overwritten, and everything is valid again after.
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    CHECK(shadows.missing_tiles(0) == 0);
}

TEST_CASE("a static change re-renders only the tiles under it") {
    render::InstanceSet instances;
    const auto id = instances.add(1, render::translation({0, 0, 0}), kUnit);
    render::SunShadows shadows;
    const auto config = small_config();
    shadows.configure(config);
    shadows.set_world_bounds({{-5000, -5000, -10}, {5000, 5000, 100}});
    render::ShadowFrame frame;
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    CHECK(frame.stats.cache_tiles == 0);

    // Moved from (0,0) (a corner of four tiles at every level) to the middle of a level-0 tile.
    instances.set_transform(id, render::translation({50, 50, 0}));
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    // Old place: the 4 tiles around the origin in each level; new place: inside
    // tile (0, 0) of every level, already among them.
    CHECK(frame.stats.cache_tiles == 4 * config.levels);
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    CHECK(frame.stats.cache_tiles == 0);

    // Dynamic objects never touch the cache.
    instances.add(2, render::translation({10, 10, 0}), kUnit, 0, render::Mobility::Dynamic);
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    CHECK(frame.stats.cache_tiles == 0);
    // Well inside level 0, which is used everywhere around it: drawn there only.
    CHECK(frame.stats.dynamic_levels == 1);
    CHECK(count_tiles(frame, render::ShadowRender::Target::Dynamic) == config.resolution * config.resolution);
    for (std::size_t i = 0; i < frame.render_count; ++i) {
        REQUIRE(frame.renders[i].list.instances.size() == 1);
        CHECK(frame.renders[i].list.ranges[0].mesh == 2);
    }
    // The dynamic depth range is fitted to the caster: its depth maps inside 0..1.
    const float depth = frame.uniforms.dynamic[0][0] * shadows.to_light(frame.current_set, {10, 10, 0}).z +
                        frame.uniforms.dynamic[0][1];
    CHECK(depth > 0.0f);
    CHECK(depth < 1.0f);
}

TEST_CASE("a sun change is baked into the other set, then cross-faded") {
    render::InstanceSet instances;
    instances.add(1, render::translation({0, 0, 0}), kUnit);
    render::SunShadows shadows;
    auto config = small_config();
    config.tile_budget = 8; // 48 tiles to bake: several frames
    shadows.configure(config);
    shadows.set_world_bounds({{-5000, -5000, -10}, {5000, 5000, 100}});
    render::ShadowFrame frame;
    const Vec3 sun0 = render::quantize_direction({-0.4f, -0.3f, -0.85f}, 1);
    for (int i = 0; i < 10; ++i) {
        shadows.prepare(view_at({0, 0, 0}, sun0), instances, frame);
    }
    CHECK(shadows.missing_tiles(0) == 0);
    CHECK(shadows.current_set() == 0);

    // Half a step: nothing happens.
    const Vec3 sun_half = render::normalize(sun0 + Vec3{0.002f, 0, 0});
    shadows.prepare(view_at({0, 0, 0}, sun_half), instances, frame);
    CHECK_FALSE(shadows.rebaking());
    CHECK(frame.stats.cache_tiles == 0);

    const Vec3 sun1 = render::normalize(sun0 + Vec3{0.1f, 0.05f, 0});
    int frames = 0;
    do {
        shadows.prepare(view_at({0, 0, 0}, sun1), instances, frame);
        CHECK(frame.stats.cache_tiles <= config.tile_budget); // spread over frames: no hitch
        CHECK(frame.current_set == (shadows.rebaking() ? 0u : 1u));
        ++frames;
    } while (shadows.rebaking() && frames < 100);
    CHECK(frames == 6); // 48 tiles, 8 per frame
    CHECK(shadows.current_set() == 1);
    CHECK(shadows.fade() == doctest::Approx(1));
    CHECK(frame.uniforms.params[2] == doctest::Approx(1)); // the old set is still fully weighted
    CHECK(frame.uniforms.sets[1].basis[3][0] > 0);         // and described
    // The fade runs for fade_seconds.
    for (int i = 0; i < 40; ++i) {
        shadows.prepare(view_at({0, 0, 0}, sun1), instances, frame);
    }
    CHECK(shadows.fade() == 0);
    CHECK_FALSE(shadows.set_live(0));
    CHECK(frame.uniforms.params[2] == 0);
    CHECK(frame.uniforms.sets[1].basis[3][0] == 0);
}

TEST_CASE("levels finer than the view needs are not used") {
    render::InstanceSet instances;
    render::SunShadows shadows;
    const auto config = small_config(); // texels of 6.25, 12.5, 25 units
    shadows.configure(config);
    shadows.set_world_bounds({{-5000, -5000, -10}, {5000, 5000, 100}});
    render::ShadowFrame frame;
    auto v = view_at({0, 0, 0});
    v.pixel_angle = 1e-3f;
    v.near_distance = 20000; // pixels of 20 units at the nearest point
    shadows.prepare(v, instances, frame);
    CHECK(shadows.first_level() == 2);
    for (std::size_t i = 0; i < frame.render_count; ++i) {
        CHECK(frame.renders[i].level == 2);
    }
    v.near_distance = 100;
    shadows.prepare(v, instances, frame);
    CHECK(shadows.first_level() == 0);
    // Zooming out a little does not switch the level off again (hysteresis).
    v.near_distance = 10000; // level 1 would do, level 0 is not twice too fine
    shadows.prepare(v, instances, frame);
    CHECK(shadows.first_level() == 0);
}

TEST_CASE("shadows that are off draw and sample nothing") {
    render::InstanceSet instances;
    instances.add(1, render::translation({0, 0, 0}), kUnit, 0, render::Mobility::Dynamic);
    render::SunShadows shadows;
    shadows.configure(render::ShadowQuality::Off);
    render::ShadowFrame frame;
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    CHECK(frame.quality == render::ShadowQuality::Off);
    CHECK(frame.render_count == 0);
    CHECK(frame.uniforms.params[0] == 0);
    CHECK(render::ShadowConfig::for_quality(render::ShadowQuality::High).levels > 0);
}

TEST_CASE("dynamic casters are drawn only into the levels where their shadow is sampled") {
    render::InstanceSet instances;
    render::SunShadows shadows;
    const auto config = small_config(); // windows of 400, 800, 1600 units around the focus
    shadows.configure(config);
    shadows.set_world_bounds({{-5000, -5000, -10}, {5000, 5000, 100}});
    render::ShadowFrame frame;
    instances.add(1, render::translation({0, 0, 0}), kUnit, 0, render::Mobility::Dynamic); // middle
    instances.add(2, render::translation({190, 0, 0}), kUnit, 0,
                  render::Mobility::Dynamic); // edge of level 0
    instances.add(3, render::translation({700, 0, 0}), kUnit, 0, render::Mobility::Dynamic);  // level 2 only
    instances.add(4, render::translation({3000, 0, 0}), kUnit, 0, render::Mobility::Dynamic); // outside all

    auto levels_of = [&](std::uint32_t mesh) {
        std::vector<std::uint32_t> out;
        for (std::size_t i = 0; i < frame.render_count; ++i) {
            for (const auto& r : frame.renders[i].list.ranges) {
                if (r.mesh == mesh) {
                    out.push_back(frame.renders[i].level);
                }
            }
        }
        return out;
    };
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    CHECK(levels_of(1) == std::vector<std::uint32_t>{0});
    CHECK(levels_of(2) == std::vector<std::uint32_t>{0, 1});
    CHECK(levels_of(3) == std::vector<std::uint32_t>{2});
    CHECK(levels_of(4).empty());
    CHECK(frame.stats.dynamic_levels == 3);

    // Far from the eye, the shader starts at a coarser level: so do the casters.
    auto v = view_at({0, 0, 0});
    v.pixel_angle = 1e-3f;
    v.eye = {0, -10000, 5000}; // pixels of about 11 units at the casters: level 1 (12.5) and up
    shadows.prepare(v, instances, frame);
    CHECK(levels_of(1) == std::vector<std::uint32_t>{1});

    // Outside the view: not drawn at all.
    v = view_at({0, 0, 0});
    v.use_view_frustum = true;
    for (auto& pl : v.view_frustum.planes) {
        pl = {0, 0, 0, 1};
    }
    v.view_frustum.planes[0] = {-1, 0, 0, 100}; // x <= 100
    shadows.prepare(v, instances, frame);
    CHECK(levels_of(1) == std::vector<std::uint32_t>{0});
    CHECK(levels_of(2).empty());
    CHECK(levels_of(3).empty());
}

namespace {

std::vector<std::uint32_t> dynamic_levels_drawn(const render::ShadowFrame& frame) {
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < frame.render_count; ++i) {
        if (frame.renders[i].target == render::ShadowRender::Target::Dynamic) {
            out.push_back(frame.renders[i].level);
        }
    }
    return out;
}

bool occupied(const render::ShadowFrame& frame, std::uint32_t level, std::uint32_t cx, std::uint32_t cy) {
    const std::uint32_t bit = cy * render::kOccupancyCells + cx;
    return ((frame.uniforms.occupancy[level][bit >> 5] >> (bit & 31)) & 1u) != 0;
}

} // namespace

TEST_CASE("the dynamic layer has its own size and marks the cells where a shadow can be") {
    render::InstanceSet instances;
    render::SunShadows shadows;
    auto config = small_config(); // level 0: a window of 400 units from -200 to 200
    config.dynamic_resolution = 32;
    config.dynamic_filter_taps = 4;
    shadows.configure(config);
    shadows.set_world_bounds({{-5000, -5000, -10}, {5000, 5000, 100}});
    render::ShadowFrame frame;
    instances.add(1, render::translation({0, 0, 0}), kUnit, 0, render::Mobility::Dynamic);
    shadows.prepare(view_at({0, 0, 0}), instances, frame);

    CHECK(frame.dynamic_resolution == 32);
    CHECK(frame.uniforms.params4[1] == doctest::Approx(32));
    CHECK(frame.uniforms.params4[2] == doctest::Approx(4));
    CHECK(frame.uniforms.params4[3] == doctest::Approx(2)); // cache texels per dynamic texel
    bool seen = false;
    for (std::size_t i = 0; i < frame.render_count; ++i) {
        const auto& r = frame.renders[i];
        if (r.target == render::ShadowRender::Target::Dynamic) {
            CHECK(r.width == 32);
            CHECK(r.height == 32);
            seen = true;
        } else {
            CHECK(r.width % 16 == 0); // cache tiles keep the cache's size (64 / 4 tiles)
        }
    }
    CHECK(seen);
    // The caster is in the middle of level 0's window: cell (8, 8) of 16 x 16. A corner is empty.
    CHECK(occupied(frame, 0, 8, 8));
    CHECK_FALSE(occupied(frame, 0, 0, 0));
    CHECK_FALSE(occupied(frame, 0, 15, 15));
    CHECK_FALSE(occupied(frame, 0, 8, 14));
    // A level without casters has no cells.
    for (std::uint32_t w = 0; w < render::kOccupancyWords; ++w) {
        CHECK(frame.uniforms.occupancy[2][w] == 0);
    }
}

TEST_CASE("moving casters that are too small are skipped") {
    render::InstanceSet instances;
    render::SunShadows shadows;
    auto config = small_config();
    config.dynamic_min_radius = 5;
    shadows.configure(config);
    shadows.set_world_bounds({{-5000, -5000, -10}, {5000, 5000, 100}});
    render::ShadowFrame frame;
    instances.add(1, render::translation({0, 0, 0}), kUnit, 0, render::Mobility::Dynamic); // radius 1.7
    instances.add(2, render::translation({0, 0, 0}), Aabb{{-10, -10, -10}, {10, 10, 10}}, 0,
                  render::Mobility::Dynamic); // radius 17
    auto drawn = [&](std::uint32_t mesh) {
        std::uint32_t n = 0;
        for (std::size_t i = 0; i < frame.render_count; ++i) {
            for (const auto& r : frame.renders[i].list.ranges) {
                n += r.mesh == mesh && frame.renders[i].target == render::ShadowRender::Target::Dynamic;
            }
        }
        return n;
    };
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    CHECK(drawn(1) == 0);
    CHECK(drawn(2) > 0);

    // By size on the screen: a pixel of 10 units at 100 units' distance (pixel angle 0.1).
    config = small_config();
    config.dynamic_min_pixels = 1;
    shadows.configure(config);
    shadows.set_world_bounds({{-5000, -5000, -10}, {5000, 5000, 100}});
    auto v = view_at({0, 0, 0});
    v.pixel_angle = 0.1f;
    shadows.prepare(v, instances, frame);
    CHECK(drawn(1) == 0); // 1.7 units: well under a pixel
    CHECK(drawn(2) > 0);  // 17 units: a few pixels
}

TEST_CASE("with a dynamic interval a level is redrawn every few frames and shown unchanged in between") {
    render::InstanceSet instances;
    render::SunShadows shadows;
    auto config = small_config(); // windows of 400, 800, 1600 units around the focus
    config.dynamic_interval = 2;
    shadows.configure(config);
    shadows.set_world_bounds({{-5000, -5000, -10}, {5000, 5000, 100}});
    render::ShadowFrame frame;
    // At the edge of level 0, so that it is drawn into levels 0 and 1.
    instances.add(2, render::translation({190, 0, 0}), kUnit, 0, render::Mobility::Dynamic);

    // Nothing was drawn before: both levels are drawn, nothing is kept.
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    CHECK(dynamic_levels_drawn(frame) == std::vector<std::uint32_t>{0, 1});
    CHECK_FALSE(frame.dynamic_retained);
    CHECK(frame.uniforms.dynamic[0][2] == doctest::Approx(1));
    CHECK(frame.uniforms.dynamic[1][2] == doctest::Approx(1));

    // The next frame draws one of them and shows the other as it was.
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    const auto second = dynamic_levels_drawn(frame);
    REQUIRE(second.size() == 1);
    const std::uint32_t kept = second[0] == 0 ? 1 : 0;
    CHECK(frame.dynamic_retained);
    CHECK(frame.stats.dynamic_skipped >= 1);
    CHECK(frame.uniforms.dynamic[kept][2] == doctest::Approx(1));
    CHECK(frame.uniforms.dynamic[kept][0] > 0);
    CHECK(occupied(frame, kept, 15, 8)); // the cells of the caster are kept too
    const float scale = frame.uniforms.dynamic[kept][0];
    const float offset = frame.uniforms.dynamic[kept][1];

    // The frame after, the other one is drawn and the first is kept with the same uniforms.
    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    const auto third = dynamic_levels_drawn(frame);
    REQUIRE(third.size() == 1);
    CHECK(third[0] == kept);
    CHECK(frame.uniforms.dynamic[second[0]][2] == doctest::Approx(1));

    shadows.prepare(view_at({0, 0, 0}), instances, frame);
    REQUIRE(dynamic_levels_drawn(frame).size() == 1);
    CHECK(dynamic_levels_drawn(frame)[0] == second[0]);
    CHECK(frame.uniforms.dynamic[kept][0] == scale); // as drawn in the second frame
    CHECK(frame.uniforms.dynamic[kept][1] == offset);

    // Windows that moved are drawn at once, whatever the interval (the caster is only in level 1 now).
    shadows.prepare(view_at({400, 0, 0}), instances, frame);
    CHECK(dynamic_levels_drawn(frame) == std::vector<std::uint32_t>{1});
}
