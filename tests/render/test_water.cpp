#include "oe/render/water.hpp"
#include "oe/render/water_ripples.hpp"
#include "oe/model/liquid.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using namespace oe;

namespace {

double area_of(const std::vector<Vec3>& p, const std::vector<std::uint32_t>& tris) {
    double a = 0;
    for (std::size_t i = 0; i + 2 < tris.size(); i += 3) {
        const Vec3 &A = p[tris[i]], &B = p[tris[i + 1]], &C = p[tris[i + 2]];
        const double c = (static_cast<double>(B.x) - A.x) * (C.y - A.y) - (static_cast<double>(B.y) - A.y) * (C.x - A.x);
        CHECK(c > 0); // counter-clockwise seen from above
        a += c * 0.5;
    }
    return a;
}

double polygon_area(const std::vector<Vec3>& p) {
    double a = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Vec3& u = p[i];
        const Vec3& v = p[(i + 1) % p.size()];
        a += static_cast<double>(u.x) * v.y - static_cast<double>(v.x) * u.y;
    }
    return std::abs(a) * 0.5;
}

} // namespace

TEST_CASE("triangulate_polygon covers convex and concave polygons in either winding") {
    // An L shape, clockwise.
    std::vector<Vec3> l{{0, 0, 0}, {0, 20, 0}, {10, 20, 0}, {10, 10, 0}, {20, 10, 0}, {20, 0, 0}};
    auto t = render::triangulate_polygon(l);
    CHECK(t.size() == 3 * 4);
    CHECK(area_of(l, t) == doctest::Approx(polygon_area(l)));

    // A comb (many reflex corners), counter-clockwise.
    std::vector<Vec3> comb{{0, 0, 0}, {50, 0, 0}, {50, 30, 0}, {40, 30, 0}, {40, 10, 0}, {30, 10, 0},
                           {30, 30, 0}, {20, 30, 0}, {20, 10, 0}, {10, 10, 0}, {10, 30, 0}, {0, 30, 0}};
    t = render::triangulate_polygon(comb);
    CHECK(t.size() == 3 * (comb.size() - 2));
    CHECK(area_of(comb, t) == doctest::Approx(polygon_area(comb)));
}

TEST_CASE("triangulate_polygon skips repeats, a closing point and collinear points") {
    std::vector<Vec3> p{{0, 0, 0}, {5, 0, 0}, {5, 0, 0}, {10, 0, 0}, {10, 10, 0}, {0, 10, 0}, {0, 0, 0}};
    const auto t = render::triangulate_polygon(p);
    CHECK(area_of(p, t) == doctest::Approx(100));
    CHECK(render::triangulate_polygon(std::vector<Vec3>{{0, 0, 0}, {1, 1, 0}}).empty());
    CHECK(render::triangulate_polygon(std::vector<Vec3>{{0, 0, 0}, {1, 1, 0}, {2, 2, 0}}).empty());
    CHECK(render::triangulate_polygon(std::vector<Vec3>{}).empty());
}

TEST_CASE("triangulate_polygon terminates on a self-intersecting polygon") {
    std::vector<Vec3> bowtie{{0, 0, 0}, {10, 10, 0}, {10, 0, 0}, {0, 10, 0}};
    const auto t = render::triangulate_polygon(bowtie);
    CHECK(t.size() % 3 == 0);
    CHECK(t.size() <= 6);
}

TEST_CASE("build_water_mesh keeps the heights of the points") {
    // A stream descending along X.
    std::vector<Vec3> p{{0, 0, -10}, {100, 0, -20}, {100, 10, -20}, {0, 10, -10}};
    const auto m = render::build_water_mesh(p, 50);
    REQUIRE(m.vertices.size() == 4);
    CHECK(m.indices.size() == 6);
    CHECK(m.submeshes.size() == 1);
    CHECK(m.bounds.min.z == -20);
    CHECK(m.bounds.max.z == -10);
    for (const auto& v : m.vertices) {
        CHECK(v.normal.z == 1);
        CHECK(v.uv.x == doctest::Approx(v.position.x / 50));
    }
    CHECK(render::build_water_mesh(std::vector<Vec3>{{0, 0, 0}}, 1).vertices.empty());
}

TEST_CASE("build_water_mesh fills every part of an outline that crosses itself") {
    // Two triangles of 25 and 75, meeting where the edges cross.
    std::vector<Vec3> p{{0, 0, 0}, {10, 10, 0}, {20, -10, 0}, {0, 10, 0}};
    const auto m = render::build_water_mesh(p, 50);
    double area = 0;
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const Vec3 a = m.vertices[m.indices[i]].position, b = m.vertices[m.indices[i + 1]].position,
                   c = m.vertices[m.indices[i + 2]].position;
        const double twice = (static_cast<double>(b.x) - a.x) * (static_cast<double>(c.y) - a.y) -
                             (static_cast<double>(b.y) - a.y) * (static_cast<double>(c.x) - a.x);
        CHECK(twice > 0); // counter-clockwise, as the ear-clipped ones
        area += twice / 2;
    }
    CHECK(area == doctest::Approx(100));
}

TEST_CASE("water mesh: two point and bent rivers follow the authored slope without a closing edge") {
    model::MapEntity river;
    river.kind = model::MapEntityKind::Liquid;
    river.widths = {6, 4};
    river.area = model::MapPolygon{{{0, 0, 30}, {100, 0, 20}}, {}, {}};
    const auto mesh = render::build_water_mesh(river, 50);
    auto sample = model::liquid_surface(river);
    REQUIRE(mesh.indices == sample.indices);
    REQUIRE(mesh.vertices.size() == sample.vertices.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
        CHECK(mesh.vertices[i].position == sample.vertices[i]);
    CHECK(area_of(sample.vertices, sample.indices) == doctest::Approx(2000));
    CHECK(sample.height(50, -9).value() == doctest::Approx(25));
    CHECK(sample.height(50, 9).value() == doctest::Approx(25));
    CHECK_FALSE(sample.height(50, 11));
    river.area->points.push_back({100, 100, -10});
    sample = model::liquid_surface(river);
    CHECK_FALSE(sample.height(60, 40));
    CHECK(sample.height(100, 50).value() == doctest::Approx(5));
}

TEST_CASE("the wave normal map tiles and holds unit normals") {
    const auto img = render::build_wave_normal_map(64);
    REQUIRE(img.width == 64);
    REQUIRE(img.rgba.size() == 64 * 64 * 4);
    CHECK(render::build_wave_normal_map(64).rgba == img.rgba); // deterministic
    CHECK(render::build_wave_normal_map(48).rgba.empty());     // not a power of two
    auto normal = [&](std::uint32_t x, std::uint32_t y) {
        const std::uint8_t* p = &img.rgba[(std::size_t{y % 64} * 64 + x % 64) * 4];
        return Vec3{p[0] / 127.5f - 1, p[1] / 127.5f - 1, p[2] / 127.5f - 1};
    };
    float max_tilt = 0, max_step = 0;
    for (std::uint32_t y = 0; y < 64; ++y) {
        for (std::uint32_t x = 0; x < 64; ++x) {
            const Vec3 n = normal(x, y);
            CHECK(std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z) == doctest::Approx(1).epsilon(0.03));
            CHECK(n.z > 0.5f);
            max_tilt = std::max(max_tilt, 1 - n.z);
            // Neighbours across the wrap differ no more than neighbours inside.
            const Vec3 r = normal(x + 1, y);
            max_step = std::max(max_step, std::abs(r.x - n.x) + std::abs(r.y - n.y));
        }
    }
    CHECK(max_tilt > 0.05f); // there are waves
    float wrap = 0;
    for (std::uint32_t y = 0; y < 64; ++y) {
        const Vec3 a = normal(63, y), b = normal(0, y);
        wrap = std::max(wrap, std::abs(a.x - b.x) + std::abs(a.y - b.y));
    }
    CHECK(wrap <= max_step + 0.02f);
}

TEST_CASE("the height texture maps the field back to heights") {
    model::Heightfield f;
    f.width = 3;
    f.height = 2;
    f.spacing = 64;
    f.origin = {-64, -32};
    f.heights = {-10, 0, 10, 20, 30, 40};
    const auto t = render::build_height_texture(f);
    REQUIRE(t.values.size() == 6);
    for (std::size_t i = 0; i < 6; ++i) {
        CHECK(t.values[i] / 65535.0f * t.scale + t.offset == doctest::Approx(f.heights[i]).epsilon(1e-3));
    }
    CHECK(t.values[0] == 0);
    CHECK(t.values[5] == 65535);
    CHECK(t.origin.x == -64);
    CHECK(t.spacing == 64);
}

TEST_CASE("water ripples: a stroke spreads where it was shed and expires on the simulation clock") {
    render::WaterRipples ripples;
    ripples.begin(0);
    CHECK_FALSE(ripples.finish());
    ripples.swimmer(5, {10, 20, -40}, true);
    const auto* grid = ripples.finish();
    REQUIRE(grid);
    const auto first = grid->waves[0];
    CHECK(first.centre.x == 10);
    CHECK(first.centre.y == 20);
    CHECK(first.centre.z == -40);
    ripples.begin(0); // paused
    ripples.swimmer(5, {10, 20, -40}, true);
    REQUIRE(ripples.finish());
    CHECK(grid->waves[0].centre == first.centre);
    for (auto mask : grid->masks) CHECK(mask <= 1);
    ripples.begin(1);
    ripples.swimmer(5, {600, 20, -40}, true);
    REQUIRE(ripples.finish());
    CHECK(grid->waves[0].centre.x == 600);
    CHECK(grid->waves[1].centre.x == 10);
    CHECK(grid->waves[1].centre.w > first.centre.w);
    CHECK(grid->waves[1].shape.w < first.shape.w);
    CHECK(grid->masks.front() == 2);
    CHECK(grid->masks[render::RippleGrid::kSide / 2] == 0);
    ripples.begin(4);
    CHECK_FALSE(ripples.finish());
}

TEST_CASE("water ripples: hull bounds, direction, wake and a stop") {
    render::WaterRipples ripples;
    ripples.begin(0);
    ripples.hull(1, {12, 0, 40}, {0, 2}, 120, 45, 400);
    const auto* grid = ripples.finish();
    REQUIRE(grid);
    const auto bow = grid->waves[0];
    CHECK(bow.centre.y > 0);
    CHECK(bow.shape.y == doctest::Approx(1));
    CHECK(bow.shape.z == 45);
    CHECK(bow.shape.w < 0);
    CHECK(grid->waves[1].centre.y == -120);
    const auto mask_at = [&](float x, float y) {
        const auto t = grid->transform;
        const auto col = static_cast<unsigned>((x - t.x) * t.z);
        const auto row = static_cast<unsigned>((y - t.y) * t.w);
        REQUIRE(col < render::RippleGrid::kSide);
        REQUIRE(row < render::RippleGrid::kSide);
        return grid->masks[row * render::RippleGrid::kSide + col];
    };
    CHECK((mask_at(12, -120) & 2u) != 0);
    CHECK((mask_at(195, -400) & 1u) != 0);
    ripples.begin(0.5);
    REQUIRE(ripples.finish());
    CHECK(grid->waves[0].centre.y == -120); // stern wash continues without a hull
    CHECK(grid->waves[0].shape.w > 0);
    ripples.begin(0); // new timeline
    CHECK_FALSE(ripples.finish());
    ripples.hull(1, {}, {1, 0}, 120, 45, 0);
    REQUIRE(ripples.finish());
    CHECK(grid->waves[0].shape.w > 0);
    CHECK(grid->waves[0].shape.z + grid->waves[0].centre.w == 120);
}

TEST_CASE("water ripples: storage is bounded and invalid positions cannot spoil the tile grid") {
    render::WaterRipples ripples;
    ripples.begin(0);
    ripples.swimmer(1, {NAN, 1, 2}, false);
    ripples.hull(2, {}, {}, 1, 1, 400);
    CHECK_FALSE(ripples.finish());
    for (unsigned i = 0; i < 80; ++i) ripples.swimmer(i, {float(i), 0, 0}, false);
    const auto* grid = ripples.finish();
    REQUIRE(grid);
    CHECK(grid->waves.front().centre.x == 79);
    CHECK(grid->waves.back().centre.x == 80 - render::RippleGrid::kCapacity);
    std::uint32_t all = 0;
    for (auto mask : grid->masks) all |= mask;
    CHECK(all == 0xffffffffu);
}

TEST_CASE("water ripples: High leaves the old course in place on turns and after a stop") {
    render::WaterRipples ripples;
    const auto sample = [&](double time, Vec3 point, Vec2 heading) {
        ripples.begin(time, render::WaterQuality::High);
        ripples.hull(1, point, heading, 100, 40, 400);
        return ripples.finish();
    };
    CHECK_FALSE(sample(0, {-85, 0, 0}, {1, 0})); // no course before the boat appeared
    const auto* grid = sample(0.24, {11, 0, 0}, {1, 0});
    REQUIRE(grid);
    CHECK(grid->waves[0].centre.x == doctest::Approx(0)); // rounded on some compilers
    CHECK(grid->waves[0].shape.x == 96);
    REQUIRE(sample(0.48, {96, 11, 0}, {0, 1}));
    const auto latest = grid->waves[0];
    CHECK(latest.centre.x == 96);
    CHECK(latest.centre.y == 0);
    CHECK(latest.shape.y == 96);
    CHECK(latest.shape.w == -40);
    CHECK(grid->waves[1].shape.x == 96);
    CHECK(grid->waves[1].shape.z == doctest::Approx(0.48));
    REQUIRE(sample(0.48, {96, 11, 0}, {0, 1})); // paused
    CHECK(grid->waves[0].shape == latest.shape);
    ripples.begin(2.8, render::WaterQuality::High);
    REQUIRE(ripples.finish());
    CHECK(grid->waves[0].centre.w == doctest::Approx(2.32));
    CHECK(grid->waves[1].centre.x == doctest::Approx(0));
    const auto t = grid->transform;
    // The first wave can now travel 350 units across the old heading.
    const auto x = static_cast<unsigned>((48 - t.x) * t.z);
    const auto y = static_cast<unsigned>((-350 - t.y) * t.w);
    REQUIRE(x < render::RippleGrid::kSide);
    REQUIRE(y < render::RippleGrid::kSide);
    CHECK((grid->masks[y * render::RippleGrid::kSide + x] & 2u) != 0);
    ripples.begin(5, render::WaterQuality::High);
    CHECK_FALSE(ripples.finish());
}

TEST_CASE("water ripples: High samples the same path through long and short frames") {
    render::WaterRipples smooth, slow;
    for (int i = 0; i <= 30; ++i) {
        for (auto* ripples : {&smooth, &slow}) {
            if (ripples == &slow && i != 0 && i != 30) continue;
            ripples->begin(i * 0.02, render::WaterQuality::High);
            ripples->hull(1, {float(i * 8), 0, 0}, {1, 0}, 100, 40, 400);
        }
    }
    const auto* a = smooth.finish();
    const auto* b = slow.finish();
    REQUIRE(a);
    REQUIRE(b);
    for (unsigned i = 0; i < 3; ++i) {
        CHECK(a->waves[i].centre.x == doctest::Approx(b->waves[i].centre.x));
        CHECK(a->waves[i].shape.x == doctest::Approx(b->waves[i].shape.x));
        CHECK(a->waves[i].shape.z == doctest::Approx(b->waves[i].shape.z));
        CHECK(a->waves[i].centre.w == doctest::Approx(b->waves[i].centre.w));
    }
    CHECK(b->waves[0].shape.x == doctest::Approx(48));
    CHECK(b->waves[1].shape.x == doctest::Approx(96));
    CHECK(b->waves[2].shape.x == doctest::Approx(96));
}

TEST_CASE("water ripples: High never draws a line through a teleport, hidden boat or tier switch") {
    render::WaterRipples ripples;
    const auto move = [&](double time, float x) {
        ripples.begin(time, render::WaterQuality::High);
        ripples.hull(1, {x, 0, 0}, {1, 0}, 100, 40, 400);
        return ripples.finish();
    };
    CHECK_FALSE(move(0, 0));
    CHECK_FALSE(move(0.1, 9000));
    ripples.begin(0.15, render::WaterQuality::High);
    CHECK_FALSE(move(0.2, 9050));
    REQUIRE(move(0.45, 9150));
    ripples.begin(0.5, render::WaterQuality::Low);
    CHECK_FALSE(ripples.finish());
    CHECK_FALSE(move(0.6, 9210));
    REQUIRE(move(0.7, 9250));
    CHECK_FALSE(move(0.5, 9300));
}

TEST_CASE("water ripples: accelerated simulation fills missed samples without extending their life") {
    render::WaterRipples ripples;
    ripples.begin(0, render::WaterQuality::High);
    ripples.hull(1, {0, 0, 0}, {1, 0}, 100, 40, 400);
    ripples.begin(1.2, render::WaterQuality::High);
    ripples.hull(1, {480, 0, 0}, {1, 0}, 100, 40, 400);
    const auto* grid = ripples.finish();
    REQUIRE(grid);
    CHECK(grid->waves[4].centre.x == doctest::Approx(85));
    CHECK(grid->waves[4].centre.w == doctest::Approx(0.96));
    CHECK(grid->waves[0].centre.x == doctest::Approx(469));
    ripples.begin(4.8, render::WaterQuality::High);
    REQUIRE(ripples.finish());
    for (auto mask : grid->masks) CHECK(mask < 16);
    ripples.begin(5, render::WaterQuality::Off);
    ripples.hull(1, {}, {1, 0}, 100, 40, 400);
    ripples.swimmer(5, {}, true);
    CHECK_FALSE(ripples.finish());
}
