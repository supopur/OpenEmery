// Edit mode of the light editor: the corners of lit polygons and the ground glow.

#include "oe/editor/light_edit.hpp"
#include "oe/editor/light_shapes.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace oe;
using editor::kGlowShape;
using editor::LightShapes;
using editor::ShapeHit;
using editor::ShapePoints;

namespace {

model::LitPolygon square(float x = 0, float size = 10) {
    model::LitPolygon p;
    p.points = {{x, 0, 0}, {x + size, 0, 0}, {x + size, size, 0}, {x, size, 0}};
    p.color = {10, 20, 30, 200};
    return p;
}

LightShapes two_squares() {
    LightShapes s;
    s.polygons = {square(), square(20)};
    return s;
}

model::GroundGlow glow() {
    model::GroundGlow g;
    g.corners = {Vec3{0, 0, 2}, Vec3{9, 0, 2}, Vec3{9, 9, 2}, Vec3{0, 9, 2}};
    return g;
}

// From above, 100 units over the ground, X to the right and Y up in the picture.
editor::PickView from_above() {
    editor::PickView v;
    v.view.m = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, -100}, {0, 0, 0, 1}}};
    v.projection.m[0][0] = v.projection.m[1][1] = 2;
    v.size = {800, 800};
    return v;
}

} // namespace

TEST_CASE("light shapes: selecting corners, whole shapes and what is gone") {
    LightShapes s = two_squares();
    s.glow = glow();
    CHECK(editor::all_points(s).size() == 12);
    ShapePoints on = editor::points_of(s, 1);
    editor::add_points(on, {{0, 2}, {1, 0}});
    CHECK(on.size() == 5);
    CHECK(editor::touched_shapes(on) == std::vector<int>{0, 1});
    CHECK(editor::whole_shapes(s, on) == std::vector<int>{1});
    editor::remove_points(on, {{1, 3}});
    CHECK(editor::whole_shapes(s, on).empty());
    s.polygons.pop_back();
    editor::prune_points(s, on);
    CHECK(on == ShapePoints{{0, 2}});
}

TEST_CASE("light shapes: deleting corners, polygons and the glow") {
    LightShapes s = two_squares();
    s.glow = glow();
    bool kept = false;
    editor::delete_points(s, {{0, 1}, {1, 0}, {1, 1}}, &kept);
    REQUIRE(s.polygons.size() == 1); // two corners are no polygon
    CHECK(s.polygons[0].points.size() == 3);
    CHECK_FALSE(kept);
    editor::delete_points(s, {{kGlowShape, 0}}, &kept);
    CHECK(kept);
    CHECK(s.glow);
    editor::delete_points(s, editor::points_of(s, kGlowShape), &kept);
    CHECK_FALSE(kept);
    CHECK_FALSE(s.glow);
}

TEST_CASE("light shapes: corners inserted and edges subdivided") {
    LightShapes s = two_squares();
    const auto made = editor::insert_point(s, {0, 3}, {0, 5, 0}); // the edge that closes it
    REQUIRE(made);
    CHECK(s.polygons[0].points.size() == 5);
    CHECK(*editor::shape_point(s, *made) == Vec3{0, 5, 0});
    editor::subdivide(s, editor::points_of(s, 1));
    CHECK(s.polygons[1].points.size() == 8);
    CHECK(s.polygons[1].points[1] == Vec3{25, 0, 0});
    s.glow = glow();
    CHECK_FALSE(editor::insert_point(s, {kGlowShape, 0}, {5, 0, 2}));
}

TEST_CASE("light shapes: extruding an edge grows the polygon, also over the end of the list") {
    for (const int first : {0, 1, 2, 3}) {
        CAPTURE(first);
        LightShapes s = two_squares();
        const int second = (first + 1) % 4;
        ShapePoints edge;
        editor::add_points(edge, {{0, first}});
        editor::add_points(edge, {{0, second}});
        const Vec3 a = *editor::shape_point(s, {0, first}), b = *editor::shape_point(s, {0, second});
        const ShapePoints made = editor::extrude(s, edge);
        REQUIRE(made.size() == 2);
        CHECK(s.polygons[0].points.size() == 6);
        CHECK(s.polygons[1].points.size() == 4);
        // The new corners lie on the old ones, each next to its own.
        const auto& points = s.polygons[0].points;
        for (const auto& m : made) {
            const Vec3 at = points[static_cast<std::size_t>(m.point)];
            CHECK((at == a || at == b));
            const std::size_t k = static_cast<std::size_t>(m.point);
            CHECK((points[(k + 1) % 6] == at || points[(k + 5) % 6] == at));
        }
    }
    LightShapes s = two_squares();
    CHECK(editor::extrude(s, editor::points_of(s, 0)).empty()); // all of it: nothing to grow
    CHECK(s == two_squares());
}

TEST_CASE("light shapes: flatten, axes and a rectangle on a wall") {
    LightShapes s;
    s.polygons = {square()};
    s.polygons[0].points[2].z = 1;
    editor::flatten(s, {{0, 0}});
    const auto n = editor::shape_normal(s, 0);
    REQUIRE(n);
    for (const Vec3& p : s.polygons[0].points) {
        const Vec3 o = s.polygons[0].points[0];
        CHECK(std::abs((p.x - o.x) * n->x + (p.y - o.y) * n->y + (p.z - o.z) * n->z) < 0.02f);
    }

    const auto wall = editor::plane_rectangle({0, 50, 100}, {30, 50, 120}, {0, 1, 0});
    REQUIRE(wall.size() == 4);
    LightShapes on_wall;
    on_wall.polygons.push_back(square());
    on_wall.polygons[0].points = wall;
    const auto out = editor::shape_normal(on_wall, 0);
    REQUIRE(out);
    CHECK(out->y == doctest::Approx(1)); // it faces the way the wall does
    for (const Vec3& p : wall) {
        CHECK(p.y == doctest::Approx(50));
    }
    CHECK(editor::plane_rectangle({0, 50, 100}, {30, 50, 100}, {0, 1, 0}).empty());
}

TEST_CASE("light shapes: copy, paste and mirror") {
    LightShapes s = two_squares();
    CHECK(editor::copy_polygons(s, {{0, 0}, {0, 1}}).empty());
    const auto copied = editor::copy_polygons(s, editor::points_of(s, 1));
    REQUIRE(copied.size() == 1);
    const ShapePoints made = editor::paste_polygons(s, editor::mirrored(copied));
    CHECK(made.size() == 4);
    REQUIRE(s.polygons.size() == 3);
    CHECK(editor::middle_of(s, made)->y == doctest::Approx(-5));
    // Turned over, it still faces the way it did (up).
    CHECK(editor::shape_normal(s, 2)->z == doctest::Approx(editor::shape_normal(s, 1)->z));
    while (!editor::paste_polygons(s, copied).empty()) {
    }
    CHECK(s.polygons.size() == model::kMaxSetupPolygons);
}

TEST_CASE("light shapes: a corner is picked before an edge, an edge before the face, and a box") {
    const LightShapes s = two_squares();
    const editor::PickView view = from_above();
    const auto at = [&](Vec3 p) { return *editor::project(view, p); };
    const auto pick = [&](Vec3 p) { return editor::pick_shape(view, s, at(p), 9); };
    REQUIRE(pick({10, 10, 0}));
    CHECK(pick({10, 10, 0})->kind == ShapeHit::Kind::Point);
    CHECK(pick({10, 10, 0})->point == 2);
    REQUIRE(pick({5, 0, 0}));
    CHECK(pick({5, 0, 0})->kind == ShapeHit::Kind::Edge);
    CHECK(pick({5, 0, 0})->points(s).size() == 2);
    REQUIRE(pick({25, 5, 0}));
    CHECK(pick({25, 5, 0})->kind == ShapeHit::Kind::Face);
    CHECK(pick({25, 5, 0})->shape == 1);
    CHECK_FALSE(pick({15, 5, 0}));
    CHECK(editor::points_in_box(view, s, at({5, -5, 0}), at({25, 15, 0})) ==
          ShapePoints{{0, 1}, {0, 2}, {1, 0}, {1, 3}});
}
