#include "oe/editor/map_document.hpp"
#include "oe/editor/pick.hpp"
#include "oe/render/camera.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace oe;
using editor::ElementId;
using editor::MapDocument;
using editor::MapLayer;
using oe::render::operator+;
using oe::render::operator-;
using oe::render::operator*;

namespace {

model::Map small_map() {
    model::Map map;
    model::MapObject car;
    car.kind = model::MapObjectKind::Vehicle;
    car.id = 7;
    car.name = "Engine 1";
    car.prototype = "mod:Prototypes/Vehicles/dlk23.e4p";
    car.position = {100, 0, 0};
    car.bounds = {{50, -50, 0}, {150, 50, 80}};
    model::MapObject tree = car;
    tree.kind = model::MapObjectKind::Object;
    tree.id = 3;
    tree.name = "Unnamed";
    tree.prototype = "Prototypes/Objects/oak.e4p";
    map.objects = {car, tree};
    model::MapEntity street;
    street.kind = model::MapEntityKind::Street;
    street.id = 11;
    street.points = {{0, 0, 0}, {200, 0, 0}};
    street.widths = {300, 300};
    map.entities = {street};
    model::MapGroup group;
    group.name = "station";
    group.members = {"Engine 1"};
    map.groups = {group};
    return map;
}

std::string property(const MapDocument& d, ElementId id, const std::string& name) {
    for (const auto& p : d.properties(id)) {
        if (p.name == name) {
            return p.value;
        }
    }
    return {};
}

// Looking straight down -Y at the origin from 1000 away, Z up.
editor::PickView camera() {
    render::Camera c;
    c.pivot = {0, 0, 0};
    c.look_along(0, 0);
    c.distance = 1000;
    return {c.view(), c.projection(1.6f), {1280, 800}};
}

} // namespace

TEST_CASE("editor map: what is placed becomes elements, grouped, named and searchable") {
    MapDocument d;
    d.set_map(small_map());
    REQUIRE(d.elements().size() == 3);
    CHECK(d.count(MapLayer::Vehicles) == 1);
    CHECK(d.count(MapLayer::Objects) == 1);
    CHECK(d.count(MapLayer::Streets) == 1);
    // Listed in the order of the layers; an unnamed object goes by its prototype and map id.
    std::vector<std::uint32_t> listed;
    d.search("", listed);
    REQUIRE(listed.size() == 3);
    CHECK(d.elements()[listed[0]].label == "oak #3");
    CHECK(d.elements()[listed[1]].label == "Engine 1");
    CHECK(d.elements()[listed[2]].layer == MapLayer::Streets);
    CHECK(d.object(0)->label == "Engine 1");
    CHECK(d.object(1)->label == "oak #3");
    CHECK(d.object(2) == nullptr);
    const ElementId car = d.object(0)->id;
    CHECK(d.find(car)->legacy_id == 7);
    CHECK(d.find(ElementId{}) == nullptr);

    std::vector<std::uint32_t> found;
    d.search("", found);
    CHECK(found.size() == 3);
    d.search("DLK23 engine", found);
    REQUIRE(found.size() == 1);
    CHECK(d.elements()[found[0]].id == car);
    d.search("#11", found);
    CHECK(found.size() == 1);
    d.search("nothing here", found);
    CHECK(found.empty());

    CHECK(property(d, car, "Prototype") == "mod:Prototypes/Vehicles/dlk23.e4p");
    CHECK(property(d, car, "Groups") == "station");
    CHECK(property(d, car, "Position") == "100.0, 0.0, 0.0");
    CHECK(property(d, d.elements()[listed[2]].id, "Width") == "300.0");
    CHECK(d.properties(ElementId{}).empty());
    CHECK(d.write().empty()); // a legacy map is only looked at
    CHECK_FALSE(d.read(ByteView{}));
}

TEST_CASE("editor pick: the ray through a place of the picture and back") {
    const editor::PickView view = camera();
    const auto centre = editor::project(view, {0, 0, 0});
    REQUIRE(centre);
    CHECK(centre->x == doctest::Approx(640));
    CHECK(centre->y == doctest::Approx(400));
    const Vec3 p{120, 30, -40};
    const auto at = editor::project(view, p);
    REQUIRE(at);
    const editor::Ray ray = editor::view_ray(view, *at);
    const Vec3 to = p - ray.origin;
    const float along = render::dot(to, ray.direction);
    CHECK(render::length(to - ray.direction * along) < 0.1f);
    CHECK_FALSE(editor::project(view, ray.origin - ray.direction * 100.0f)); // behind the camera
    std::vector<std::pair<Vec2, Vec2>> segments;
    editor::screen_segments(view, {p, ray.origin - ray.direction * 500.0f}, false, segments);
    CHECK(segments.size() == 1); // cut, not dropped
}

TEST_CASE("editor pick: the ground of a large map is met from far away, and nothing beside it") {
    model::Heightfield t;
    t.width = t.height = 129;
    t.spacing = 2048;
    t.origin = {-131072, -131072};
    t.heights.assign(std::size_t{t.width} * t.height, 100.0f);
    const Vec3 slant = render::normalize(Vec3{1, 0, -1});
    const auto hit = editor::ray_terrain(t, {{-300000, 0, 300100}, slant});
    REQUIRE(hit);
    CHECK(std::abs(hit->x) < 50);
    CHECK(std::abs(hit->z - 100) < 50);
    const auto down = editor::ray_terrain(t, {{500, 500, 390000}, {0, 0, -1}});
    REQUIRE(down);
    CHECK(down->x == doctest::Approx(500));
    CHECK_FALSE(editor::ray_terrain(t, {{0, 0, 1000}, {0, 0, 1}}));
    CHECK_FALSE(editor::ray_terrain(t, {{-300000, 0, 1000}, {-1, 0, 0}}));
}

TEST_CASE("editor pick: lines first, then what the ray meets from the front, then areas") {
    const editor::PickView view = camera();
    const editor::Ray ray = editor::view_ray(view, {640, 400});
    const float d = ray.direction.y > 0 ? 1.0f : -1.0f; // which way the camera looks
    render::RenderMesh quad;
    for (const Vec3 p : {Vec3{-100, 0, -100}, Vec3{100, 0, -100}, Vec3{100, 0, 100}, Vec3{-100, 0, 100}}) {
        render::Vertex v;
        v.position = p;
        quad.vertices.push_back(v);
    }
    quad.indices = {0, 1, 2, 0, 2, 3};
    quad.bounds = {{-100, 0, -100}, {100, 0, 100}};

    editor::PickShapes shapes;
    const ElementId near{1}, far{2}, box{3}, line{4}, area{5}, aside{6};
    shapes.add_mesh(far, quad, render::translation({0, 200 * d, 0}));
    shapes.add_mesh(near, quad, render::translation({0, -200 * d, 0}));
    shapes.add_mesh(near, quad, render::translation({0, -100 * d, 0})); // two parts: listed once
    shapes.add_box(box, {{-10, -10, -10}, {10, 10, 10}});
    shapes.add_line(line, {{-300, 0, 0}, {300, 0, 0}}, false);
    shapes.add_area(area, {{-400, 0, -200}, {400, 0, -200}, {400, 0, 200}, {-400, 0, 200}});
    shapes.add_mesh(aside, quad, render::translation({2000, 0, 0}));

    const auto hits = shapes.pick(view, {640, 400}, 5);
    REQUIRE(hits.size() == 5);
    CHECK(hits[0].id == line);
    CHECK(hits[1].id == near);
    CHECK(hits[2].id == box);
    CHECK(hits[3].id == far);
    CHECK(hits[4].id == area);
    const auto filtered = shapes.pick(view, {640, 400}, 5, [&](ElementId id) { return id == far; });
    REQUIRE(filtered.size() == 1);
    CHECK(shapes.pick(view, {5, 5}, 5).empty());

    CHECK(shapes.has(aside));
    CHECK_FALSE(shapes.has(ElementId{9}));
    const auto target = shapes.target(aside);
    REQUIRE(target);
    CHECK_FALSE(target->on_screen_only);
    const auto back = shapes.pick_ray({target->point + target->normal * 2.0f, target->normal * -1.0f});
    CHECK(std::any_of(back.begin(), back.end(), [&](const auto& h) { return h.id == aside; }));
    CHECK(shapes.target(line)->on_screen_only);
}

TEST_CASE("render instances: a hidden one is not drawn or picked") {
    render::InstanceSet set;
    const Aabb bounds{{-1, -1, -1}, {1, 1, 1}};
    const auto id = set.add(1, Mat4{}, bounds);
    set.add(2, render::translation({100, 0, 0}), bounds);
    render::DrawList list;
    render::CullFilter all;
    const auto count = [&] {
        std::size_t n = 0;
        set.for_each(all, [&](auto, const auto&, const auto&) { ++n; });
        return n;
    };
    CHECK(count() == 2);
    set.set_visible(id, false);
    CHECK(count() == 1);
    CHECK_FALSE(set.pick({-10, 0, 0}, {1, 0, 0}, 10).value_or(render::InstanceSet::Pick{}).id == id);
    set.set_visible(id, true);
    CHECK(count() == 2);
}
