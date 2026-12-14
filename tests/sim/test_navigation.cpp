#include "sim_test_maps.hpp"

#include "oe/sim/nav_grid.hpp"
#include "oe/sim/road_graph.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

using namespace oe;
using namespace oe::sim;

namespace {

float route_length(const std::vector<RoutePoint>& r) {
    float len = 0;
    for (std::size_t i = 1; i < r.size(); ++i) {
        len += distance_xy(r[i - 1].position, r[i].position);
    }
    return len;
}

bool passes_near(const std::vector<RoutePoint>& r, Vec3 p, float within) {
    for (const auto& q : r) {
        if (distance_xy(q.position, p) < within) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("road graph: crossings, T junctions and dead ends") {
    const auto map = test::cross_map();
    const auto g = RoadGraph::build(map);
    CHECK(g.streets() == 4);
    CHECK(g.crossings() == 1); // east-west x north-south
    CHECK(g.joins() == 1);     // the side street's south end
    CHECK(g.components() == 2); // the connected three, and the lone street

    auto near = g.nearest({790, 900, 0}, false, 500);
    REQUIRE(near);
    CHECK(near->distance == doctest::Approx(10).epsilon(0.01));
    CHECK_FALSE(g.nearest({-1500, -1500, 0}, false, 100));

    // West end to the side street: along east-west, through the junction at x = 800.
    auto from = g.nearest({-1490, 0, 0}, false, 200);
    auto to = g.nearest({800, 900, 0}, false, 200);
    REQUIRE(from);
    REQUIRE(to);
    RouteScratch scratch;
    std::vector<RoutePoint> route;
    REQUIRE(g.find_route(*from, *to, scratch, route));
    CHECK(passes_near(route, {800, 7, 0}, 30));
    CHECK(passes_near(route, {0, 20, 0}, 5));
    CHECK(route_length(route) == doctest::Approx(1490 + 800 + 900).epsilon(0.02));
    CHECK(route.front().half_width == doctest::Approx(300)); // twice the stored 150 (street_half_width)

    // The lone street cannot be reached; a second search reuses the scratch.
    auto alone = g.nearest({-1500, 1800, 0}, false, 100);
    REQUIRE(alone);
    CHECK_FALSE(g.find_route(*from, *alone, scratch, route));
    REQUIRE(g.find_route(*to, *from, scratch, route));
    CHECK(route_length(route) == doctest::Approx(1490 + 800 + 900).epsilon(0.02));
}

TEST_CASE("road graph: a street passing above another is not joined to it") {
    auto map = test::flat_map();
    test::add_street(map, {{-1000, 0, 0}, {1000, 0, 0}}, 150, "below");
    test::add_street(map, {{0, -1000, 600}, {0, 1000, 600}}, 150, "bridge");
    const auto g = RoadGraph::build(map);
    CHECK(g.crossings() == 0);
    CHECK(g.components() == 2);
}

TEST_CASE("road graph: streets over water are waterways") {
    auto map = test::flat_map();
    // Water in area cells covering x 0..1024 (columns 128..135 of 256 at 16 units each... of this 4096 map).
    test::set_area(map, 128, 0, 160, 255, 253);
    test::add_street(map, {{-1000, 0, 0}, {-100, 0, 0}}, 100, "road");
    test::add_street(map, {{200, -1000, 0}, {200, 0, 0}, {300, 1000, 0}}, 100, "river");
    const auto grid = NavGrid::build(map);
    RoadGraph::Options o;
    o.grid = &grid;
    const auto g = RoadGraph::build(map, o);
    std::size_t water = 0;
    for (const auto& e : g.edges()) {
        water += e.water;
    }
    CHECK(water == 2);
    CHECK(g.nearest({250, 0, 0}, true, 200));
    const auto land = g.nearest({250, 0, 0}, false, 1e9f);
    REQUIRE(land);
    CHECK(land->point.x < 0);
}

TEST_CASE("nav grid: area grid, streets and areas set the ground") {
    auto map = test::flat_map();
    // Map extent 4096: area cells are 16 units. Outside below y = -1536 (rows 0..31), water in a band.
    test::set_area(map, 0, 0, 255, 31, 255);
    test::set_area(map, 0, 120, 255, 135, 253); // y from -128 to +128
    // A bridge street across the water.
    test::add_street(map, {{500, -600, 100}, {500, 600, 100}}, 80, "bridge");
    // A barricade area.
    model::MapEntity wall;
    wall.kind = model::MapEntityKind::VirtualObject;
    wall.reference = "Barricade";
    wall.area = model::MapPolygon{{{-1000, 400, 0}, {1000, 400, 0}, {1000, 460, 0}, {-1000, 460, 0}}, {}, {}};
    map.entities.push_back(wall);

    model::TerrainTypes types;
    model::TerrainType barricade;
    barricade.name = "Barricade";
    barricade.speed[static_cast<std::size_t>(MoverClass::Airplane)] = 1;
    types.types.push_back(barricade);
    model::TerrainType free;
    free.name = "Freely accessible";
    free.speed.fill(1);
    types.types.push_back(free);

    NavGrid::Options opt;
    opt.terrain_types = &types;
    const auto g = NavGrid::build(map, opt);
    CHECK(g.width() == 64);
    CHECK_FALSE(g.passable(MoverClass::Civilian, 0, -1800)); // outside
    CHECK_FALSE(g.passable(MoverClass::Civilian, 0, 0));     // water
    CHECK(g.passable(MoverClass::Boat, 0, 0));
    CHECK(g.passable(MoverClass::Civilian, 500, 0)); // the bridge
    CHECK(g.deck_height(500, 0).value_or(0) == doctest::Approx(100));
    CHECK_FALSE(g.deck_height(0, 1000));
    CHECK_FALSE(g.passable(MoverClass::Squad, 0, 430)); // the barricade
    CHECK(g.passable(MoverClass::Airplane, 0, 430));
    CHECK(g.passable(MoverClass::Civilian, 0, 1000));

    // From south of the water to north of the barricade: over the bridge, round the barricade's end.
    GridSearchScratch scratch;
    std::vector<Vec3> path;
    REQUIRE(g.find_path(MoverClass::Civilian, {-500, -800, 0}, {-500, 800, 0}, scratch, path));
    Vec3 prev{-500, -800, 0};
    bool used_bridge = false;
    for (const auto& p : path) {
        CHECK(g.line_passable(MoverClass::Civilian, prev, p));
        used_bridge = used_bridge || (std::abs(p.x - 500) < 160 && std::abs(p.y) < 300); // deck: 500 ± 160
        prev = p;
    }
    CHECK(used_bridge);
    CHECK(path.back().x == doctest::Approx(-500));
    // No way for a car into the water.
    CHECK_FALSE(g.find_path(MoverClass::Car, {-500, -800, 0}, {-500, 0, 0}, scratch, path));
    auto snapped = g.nearest_passable(MoverClass::Civilian, {-500, 0, 0}, 500);
    REQUIRE(snapped);
    CHECK(std::abs(snapped->y) > 120);
}
