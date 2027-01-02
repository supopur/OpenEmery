#include "sim_test_maps.hpp"

#include "oe/sim/nav_grid.hpp"
#include "oe/sim/obstacles.hpp"
#include "oe/sim/road_graph.hpp"
#include "oe/sim/simulation.hpp"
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

TEST_CASE("nav grid: obstacles stop people, not vehicles, and never the road") {
    auto map = test::flat_map();
    test::add_street(map, {{-2000, 0, 0}, {2000, 0, 0}}, 80, "road");
    auto g = NavGrid::build(map);
    // A house south of the road, turned 30 degrees; its rectangle reaches onto the road.
    const std::size_t marked = g.add_obstacle({0, -400, 0}, 500, 300, 0.5f);
    CHECK(marked > 50);
    CHECK_FALSE(g.passable(MoverClass::Civilian, 0, -400));
    CHECK_FALSE(g.passable(MoverClass::Squad, 0, -400));
    CHECK(g.passable(MoverClass::Car, 0, -400));
    CHECK(g.passable(MoverClass::Civilian, 0, 0)); // the road stays open
    CHECK(g.road_share({0, 0, 0}, 300, 100, 0) > 0.5f);
    CHECK(g.road_share({0, -400, 0}, 100, 100, 0) == doctest::Approx(0));

    // A walk past the house goes round it.
    GridSearchScratch scratch;
    std::vector<Vec3> path;
    REQUIRE(g.find_path(MoverClass::Civilian, {-900, -400, 0}, {900, -400, 0}, scratch, path));
    Vec3 prev{-900, -400, 0};
    for (const Vec3& p : path) {
        for (int k = 1; k <= 20; ++k) {
            const Vec3 q = lerp(prev, p, static_cast<float>(k) / 20);
            CHECK(g.passable(MoverClass::Civilian, q.x, q.y));
        }
        prev = p;
    }
}

TEST_CASE("nav grid: thin barriers between centres cover land and lift independently") {
    auto map = test::flat_map();
    test::add_street(map, {{-1000, 0, 0}, {1000, 0, 0}}, 80, "road");
    auto g = NavGrid::build(map);
    constexpr Vec3 panel{0, 160, 0}; // x=0 lies between columns, y=160 is the road edge
    constexpr Vec3 a{-256, 224, 0}, b{256, 224, 0};
    REQUIRE(g.add_obstacle(panel, 2, 80, 0) > 0);
    CHECK_FALSE(g.line_passable(MoverClass::Civilian, a, b));
    CHECK(g.line_passable(MoverClass::Car, a, b));
    CHECK(g.passable(MoverClass::Squad, 0, 96)); // road
    CHECK(g.passable(MoverClass::Squad, 0, 288)); // beyond the end
    g.add_obstacle(panel, 2, 80, 0);
    g.remove_obstacle(panel, 2, 80, 0);
    CHECK_FALSE(g.line_passable(MoverClass::Squad, a, b));
    g.remove_obstacle(panel, 2, 80, 0);
    CHECK(g.line_passable(MoverClass::Squad, a, b));

    // At 45 degrees this cell's centre is more than half a cell from the panel.
    constexpr Vec3 diagonal{0, 528, 0};
    REQUIRE(g.add_obstacle(diagonal, 80, 2, kPi / 4) > 0);
    CHECK_FALSE(g.passable(MoverClass::Squad, 32, 608));
    g.remove_obstacle(diagonal, 80, 2, kPi / 4);
    CHECK(g.passable(MoverClass::Squad, 32, 608));
    CHECK(g.add_obstacle({0, 512, 0}, 4, 4, 0) == 0); // a small post is not a panel
}

TEST_CASE("road graph: a route starts the way the vehicle faces") {
    auto map = test::flat_map();
    // A ring: south, east, north and west sides. The vehicle stands on the south side near its
    // west end, facing east; the goal is on the north side, a little nearer turning round.
    test::add_street(map, {{-1500, -1500, 0}, {1500, -1500, 0}, {1500, 1500, 0}, {-1500, 1500, 0},
                           {-1500, -1500, 0}},
                     100, "ring");
    const auto g = RoadGraph::build(map);
    const auto from = g.nearest({-1300, -1500, 0}, false, 200, 0.0f);
    const auto to = g.nearest({500, 1500, 0}, false, 200);
    REQUIRE(from);
    REQUIRE(to);
    RouteScratch scratch;
    std::vector<RoutePoint> route;
    REQUIRE(g.find_route(*from, *to, scratch, route));
    CHECK(passes_near(route, {-1500, -1500, 0}, 5)); // no heading: the short way, behind
    REQUIRE(g.find_route(*from, *to, scratch, route, 0.0f));
    CHECK(passes_near(route, {1500, -1500, 0}, 5)); // facing east: on round the ring
    CHECK_FALSE(passes_near(route, {-1500, -1500, 0}, 5));

    // In a crossing, the street along the heading wins over the crossing one.
    const auto cross = test::cross_map();
    const auto cg = RoadGraph::build(cross);
    const auto along = cg.nearest({30, 25, 0}, false, 300, kPi / 2); // facing north, nearer east-west
    REQUIRE(along);
    const RoadEdge& e = cg.edges()[along->edge];
    CHECK(std::abs(cg.nodes()[e.a].x - cg.nodes()[e.b].x) < 1); // north-south
}

TEST_CASE("road graph: nearby turn behind the start avoids a loop around a median") {
    auto map = test::flat_map();
    test::add_street(map, {{0, 0, 0}, {0, -900, 0}, {300, -900, 0}, {300, 0, 0}, {0, 0, 0},
                           {-800, 0, 0}}, 50, "median");
    const auto graph = RoadGraph::build(map);
    const auto from = graph.nearest({0, -100, 0}, false, 50);
    const auto to = graph.nearest({-600, 0, 0}, false, 50);
    REQUIRE(from);
    REQUIRE(to);
    RouteScratch scratch;
    std::vector<RoutePoint> route;
    REQUIRE(graph.find_route(*from, *to, scratch, route, -1.5707963f));
    CHECK(passes_near(route, {0, 0, 0}, 5));
    CHECK_FALSE(passes_near(route, {0, -900, 0}, 5));
}

TEST_CASE("vehicle planner: drives round a wall, and turns round for what is behind") {
    ObstacleSet walls;
    walls.add({600, 0, 50, 500, 0, 0, 200, ObjectId{1}}); // across the straight line
    VehiclePlanRequest request;
    request.goal = {1400, 0, 0};
    request.ground = [&](Vec3 p, float heading, bool& road) {
        road = false;
        return walls.blocked({p.x, p.y, 100, 50, heading, 0, 150, {}}) ? -1.0f : 1.0f;
    };
    VehiclePlanResult result;
    REQUIRE(plan_around(request, result));
    CHECK(result.reached);
    float widest = 0;
    for (const Vec3& p : result.points) {
        CHECK_FALSE(walls.blocked({p.x, p.y, 1, 1, 0, 0, 150, {}}));
        widest = std::max(widest, std::abs(p.y));
    }
    CHECK(widest > 500);

    request.goal = {-800, 0, 0}; // straight behind, forwards only: a loop, not a spot turn
    request.reverse = false;
    REQUIRE(plan_around(request, result));
    CHECK(result.reached);
    CHECK(result.points.size() > 800 / 75);
}

TEST_CASE("vehicle planner: leaving a long street for a blocked driveway within the search budget") {
    ObstacleSet walls;
    walls.add({600, 280, 90, 50, 0, 0, 130, ObjectId{1}});
    VehiclePlanRequest request;
    request.goal = {600, 600, 0};
    request.goal_radius = 105;
    request.budget = 2000;
    request.off_road_goal = true;
    request.min_ground_cost = 1;
    const auto body = [](Vec3 p, float heading) { return Obstacle{p.x, p.y, 85, 40, heading, 0, 120, {}}; };
    request.ground = [&](Vec3 p, float heading, bool& road) {
        road = std::abs(p.y) <= 150;
        if (walls.blocked(body(p, heading))) return -1.f;
        return road ? 1.f : 3.f;
    };
    VehiclePlanResult result;
    REQUIRE(plan_around(request, result));
    REQUIRE(result.reached);
    REQUIRE_FALSE(result.points.empty());
    CHECK(distance_xy(result.points.back(), request.goal) <= request.goal_radius);
    for (std::size_t i = 0; i < result.points.size(); ++i) {
        CHECK_FALSE(walls.blocked(body(result.points[i], result.headings[i])));
    }
}

TEST_CASE("vehicle planner: rejoins a route line where it meets it, facing along it") {
    // A car facing east in a car park; the route runs north up a street at x 1000 from y -200.
    // Aimed at the route's first point it would loop round to touch it; aimed at the line it turns
    // up the street and joins it there, facing north.
    VehiclePlanRequest request;
    request.start = {0, 0, 0};
    request.heading = 0;
    request.turn_radius = 150;
    request.goal_radius = 100;
    request.goal = {1000, -200, 0};
    request.goal_line = {{1000, -200, 0}, {1000, 600, 0}, {1000, 1400, 0}};
    request.ground = [](Vec3, float, bool& road) {
        road = false;
        return 1.0f;
    };
    VehiclePlanResult result;
    REQUIRE(plan_around(request, result));
    REQUIRE(result.reached);
    REQUIRE(result.points.size() >= 2);
    for (bool back : result.backwards) {
        CHECK_FALSE(back);
    }
    const Vec3 a = result.points[result.points.size() - 2], b = result.points.back();
    CHECK(std::abs(b.x - 1000) < 120);
    CHECK(b.y > -150);                 // not back down at the first point
    CHECK(b.y - a.y > std::abs(b.x - a.x)); // heading north
    REQUIRE(result.headings.size() == result.points.size());
    const float north = std::atan2(1.0f, 0.0f);
    CHECK(std::abs(wrap_angle(result.headings.back() - north)) <= request.goal_heading_tolerance);
    CHECK(std::abs(wrap_angle(std::atan2(b.y - a.y, b.x - a.x) - north)) <= request.goal_heading_tolerance);
    float lowest = 0;
    for (const Vec3& p : result.points) {
        lowest = std::min(lowest, p.y);
    }
    CHECK(lowest > -250); // no loop south to reach it
}

TEST_CASE("water navigation: boats and ships move around an island at launch height") {
    MoverClass cls = MoverClass::Boat;
    SUBCASE("rescue boat") {}
    SUBCASE("fire ship") { cls = MoverClass::Ship; }

    auto map = test::flat_map();
    test::set_area(map, 16, 16, 239, 239, 253);
    test::set_area(map, 112, 96, 143, 159, 254);
    model::MapObject vessel;
    vessel.kind = model::MapObjectKind::Vehicle;
    vessel.id = 7;
    vessel.position = {-992, -32, 120};
    vessel.prototype = "vessel";
    map.objects.push_back(vessel);
    SimSetup setup;
    setup.units[vessel.prototype].mover_class = cls;
    Simulation sim(map, setup);
    const ObjectId id{7};
    const auto* mover = sim.world().mover(id);
    REQUIRE(mover);
    REQUIRE(mover->params.mover_class == cls);
    CHECK_FALSE(mover->ground_vehicle());
    const Vec3 goal{992, -32, 0};
    REQUIRE_FALSE(sim.grid().line_passable(cls, vessel.position, goal));
    sim.submit(cmd::MoveTo{id, goal});
    bool around = false;
    for (int tick = 0; tick < 400; ++tick) {
        sim.tick();
        const auto pos = sim.world().position(mover->slot);
        REQUIRE(sim.grid().passable(cls, pos.x, pos.y));
        REQUIRE(pos.z == doctest::Approx(vessel.position.z));
        if (pos.y <= -512 || pos.y >= 512) around = true;
        if (mover->actions.empty()) break;
    }
    CHECK(around);
    CHECK(mover->actions.empty());
    CHECK(distance_xy(sim.world().position(mover->slot), goal) < 1);

    // A shore click should stop in navigable water.
    sim.execute(cmd::MoveTo{id, {2000, -32, 0}});
    for (int tick = 0; tick < 200; ++tick) sim.tick();
    const auto bank = sim.world().position(mover->slot);
    CHECK(bank.x > 1600);
    CHECK(sim.grid().passable(cls, bank.x, bank.y));
    CHECK(bank.z == doctest::Approx(vessel.position.z));
}

TEST_CASE("water navigation: a mapped channel cannot take a ship through shallows") {
    auto map = test::flat_map();
    test::set_area(map, 0, 96, 255, 159, 253);
    test::add_street(map, {{-1500, 0, 0}, {1500, 0, 0}}, 120, "channel");
    model::MapEntity shallows;
    shallows.kind = model::MapEntityKind::VirtualObject;
    shallows.reference = "Shallow Water";
    shallows.area = model::MapPolygon{{{-200, -600, 0}, {200, -600, 0}, {200, 600, 0}, {-200, 600, 0}}, {}, {}};
    map.entities.push_back(shallows);
    model::TerrainTypes types;
    model::TerrainType shallow;
    shallow.name = shallows.reference;
    shallow.speed[static_cast<std::size_t>(MoverClass::Boat)] = 1;
    types.types.push_back(shallow);
    SimSetup setup;
    setup.terrain_types = &types;
    setup.units["ship"].mover_class = MoverClass::Ship;
    model::MapObject ship;
    ship.kind = model::MapObjectKind::Vehicle;
    ship.id = 7;
    ship.position = {-992, 0, 0};
    ship.prototype = "ship";
    map.objects.push_back(ship);
    Simulation sim(map, setup);
    const ObjectId id{7};
    REQUIRE(sim.grid().passable(MoverClass::Boat, 0, 0));
    REQUIRE_FALSE(sim.grid().passable(MoverClass::Ship, 0, 0));
    sim.submit(cmd::MoveTo{id, {992, 0, 0}});
    for (int tick = 0; tick < 200; ++tick) sim.tick();
    CHECK(distance_xy(ship.position, sim.world().position(sim.world().slot(id))) < 1);
}

TEST_CASE("road graph: the link from a side street into a wide road is as narrow as the side street") {
    auto map = test::flat_map();
    test::add_street(map, {{-1500, 0, 0}, {1500, 0, 0}}, 400, "motorway");
    test::add_street(map, {{0, 1500, 0}, {0, 300, 0}}, 100, "slip road");
    const auto g = RoadGraph::build(map);
    REQUIRE(g.joins() == 1);
    int links = 0;
    for (const auto& e : g.edges()) {
        if (e.street == 1 && e.length < 400) {
            ++links;
            CHECK(e.half_width == doctest::Approx(200)); // 800 put its lane on the verge beside it
        }
    }
    CHECK(links == 1);
}

TEST_CASE("road graph: a route leaves its street and enters the last one by the end that is open") {
    auto map = test::flat_map();
    test::add_street(map, {{-1000, -500, 0}, {1000, -500, 0}, {1000, 500, 0}, {-1000, 500, 0}, {-1000, -500, 0}}, 100);
    const auto g = RoadGraph::build(map);
    const auto from = g.nearest({200, -500, 0}, false, 50), to = g.nearest({200, 500, 0}, false, 50);
    REQUIRE(from);
    REQUIRE(to);
    RouteScratch scratch;
    std::vector<RoutePoint> route;
    REQUIRE(g.find_route(*from, *to, scratch, route));
    CHECK(passes_near(route, {1000, 0, 0}, 600)); // the short way, by the east side
    CHECK(route_length(route) == doctest::Approx(2600).epsilon(0.02));
    const auto& e = g.edges()[from->edge];
    const auto east = g.nodes()[e.a].x > g.nodes()[e.b].x ? e.a : e.b;
    REQUIRE(g.find_route(*from, *to, scratch, route, std::numeric_limits<float>::quiet_NaN(), nullptr, nullptr, east));
    CHECK(route_length(route) == doctest::Approx(3400).epsilon(0.02));
}

TEST_CASE("vehicle planner: every pose of a way is free with the heading it gives") {
    // A gap of 180 for a vehicle 100 wide and 240 long, well aside of the straight line.
    ObstacleSet walls;
    walls.add({600, -900, 30, 810, 0, 0, 200, ObjectId{1}});  // y -1710 .. -90
    walls.add({600, 1000, 30, 910, 0, 0, 200, ObjectId{2}});  // y 90 .. 1910
    const auto body = [](Vec3 p, float heading) { return Obstacle{p.x, p.y, 120, 50, heading, 0, 150, {}}; };
    VehiclePlanRequest request;
    request.start = {0, 500, 0};
    request.heading = 0.37f; // no multiple of the search's headings
    request.goal = {1300, -500, 0};
    request.turn_radius = 200;
    request.ground = [&](Vec3 p, float heading, bool& road) {
        road = false;
        return walls.blocked(body(p, heading)) ? -1.0f : 1.0f;
    };
    VehiclePlanResult result;
    REQUIRE(plan_around(request, result));
    REQUIRE(result.reached);
    REQUIRE(result.headings.size() == result.points.size());
    Vec3 last = request.start;
    float facing = request.heading;
    for (std::size_t i = 0; i < result.points.size(); ++i) {
        CHECK_FALSE(walls.blocked(body(result.points[i], result.headings[i])));
        const float moved = distance_xy(last, result.points[i]);
        // No sharper than it can steer.
        CHECK(std::abs(wrap_angle(result.headings[i] - facing)) <= moved / request.turn_radius * 1.1f + 0.01f);
        last = result.points[i];
        facing = result.headings[i];
    }
}

TEST_CASE("vehicle planner: a place that is walled in is given up early") {
    ObstacleSet walls;
    for (const float side : {-1.0f, 1.0f}) {
        walls.add({3000 + side * 400, 0, 30, 430, 0, 0, 200, ObjectId{1}});
        walls.add({3000, side * 400, 430, 30, 0, 0, 200, ObjectId{2}});
    }
    VehiclePlanRequest request;
    request.goal = {3000, 0, 0};
    request.goal_radius = 100;
    request.budget = 60000;
    request.ground = [&](Vec3 p, float heading, bool& road) {
        road = false;
        return walls.blocked({p.x, p.y, 100, 50, heading, 0, 150, {}}) ? -1.0f : 1.0f;
    };
    VehiclePlanResult result;
    plan_around(request, result);
    CHECK_FALSE(result.reached);
    CHECK(result.tried <= 6000);
}

TEST_CASE("ground flood: measures the way round a wall and does not get into a closed yard") {
    ObstacleSet walls;
    walls.add({500, 0, 30, 800, 0, 0, 200, ObjectId{1}});
    for (const float side : {-1.0f, 1.0f}) {
        walls.add({-900 + side * 300, 0, 30, 330, 0, 0, 200, ObjectId{2}});
        walls.add({-900, side * 300, 330, 30, 0, 0, 200, ObjectId{3}});
    }
    const GroundFlood flood({0, 0, 0}, 2000, [&](Vec3 p, float heading) {
        return !walls.blocked({p.x, p.y, 100, 50, heading, 0, 150, {}});
    });
    CHECK(flood.distance({300, 0, 0}) == doctest::Approx(300).epsilon(0.35));
    CHECK(flood.distance({1000, 0, 0}) > 1700); // 1000 through the wall
    CHECK(flood.distance({-900, 0, 0}) < 0);
    CHECK(flood.tried() > 0);
}

TEST_CASE("water navigation: exact polygon edges, strict heights and changed dive sites") {
    auto map = test::flat_map();
    model::TerrainTypes types;
    auto& deep = types.types.emplace_back();
    deep.name = "Deep Water";
    deep.speed[static_cast<std::size_t>(MoverClass::Boat)] = 1;
    auto& dive = types.types.emplace_back();
    dive.name = "Diver";
    dive.speed[static_cast<std::size_t>(MoverClass::Diver)] = 1;
    auto& site = map.entities.emplace_back();
    site.kind = model::MapEntityKind::VirtualObject;
    site.reference = "Deep Water";
    site.bounds = Aabb{{-105, -100, -10}, {105, 100, 20}};
    site.area.emplace().points = {{-105, -100, -10}, {105, -100, -10}, {105, 100, -10}, {-105, 100, -10}};
    SimSetup setup;
    setup.terrain_types = &types;
    Simulation sim(map, setup);
    CHECK(sim.water_at({104, 0, 0}, false));
    CHECK_FALSE(sim.water_at({106, 0, 0}));
    CHECK_FALSE(sim.water_at({104, 0, -10}, false));
    CHECK_FALSE(sim.water_at({104, 0, 20}, false));
    CHECK(sim.water_at({104, 0, 20}, true));
    CHECK_FALSE(sim.exists_dive_area());
    sim.execute(cmd::SetAreaTerrain{0, "Diver"});
    CHECK(sim.exists_dive_area());
    CHECK(sim.is_submergible({104, 0, 0}));
    CHECK_FALSE(sim.is_submergible({106, 0, 0}));
    sim.execute(cmd::SetAreaTerrain{0, "Deep Water"});
    CHECK_FALSE(sim.exists_dive_area());
}

TEST_CASE("water navigation: boats ride the sloping mesh under a bridge and follow a drifting target") {
    auto map = test::flat_map();
    test::set_area(map, 0, 96, 255, 159, 253);
    auto& river = map.entities.emplace_back();
    river.kind = model::MapEntityKind::Liquid;
    river.name = "river";
    river.area.emplace().points = {{-2000, -512, 100}, {2000, -512, 300},
                                   {2000, 512, 300}, {-2000, 512, 100}};
    test::add_street(map, {{0, -1300, 500}, {0, 1300, 500}}, 120, "bridge");
    map.environment.current_direction = {1, 0, 0};
    map.environment.current_min = 0.4f;
    map.environment.current_max = 1.2f;
    SimSetup setup;
    setup.units["vessel"].mover_class = MoverClass::Boat;
    Simulation sim(map, setup);
    REQUIRE(sim.grid().passable(MoverClass::Boat, 0, 0));
    CHECK(sim.grid().passable(MoverClass::Car, 0, 0));
    CHECK(sim.water_at({0, 0, 200}));
    CHECK_FALSE(sim.water_at({0, 0, 500}));
    CHECK(sim.water_speed_factor({-1, 1, 0}) == doctest::Approx(0.7f));
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "vessel", "", {-1000, 0, 150}, 0, kNoPlayer});
    const auto swimmer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {600, 0, 230}, 0, kNoPlayer});
    sim.execute(cmd::MoveTo{id, {600, 0, 230}, ActionInsert::NewList, false, 0, swimmer});
    const auto position = [&] { return sim.world().position(sim.world().slot(id)); };
    for (int i = 0; i < 250; ++i) {
        if (i == 20) sim.execute(cmd::SetPosition{swimmer, {1300, 0, 265}});
        sim.tick();
        CHECK(position().z == doctest::Approx(200 + 0.05f * position().x).epsilon(0.0001));
    }
    CHECK(position().x == doctest::Approx(1300));
    sim.execute(cmd::SetLiquidActive{"river", false});
    CHECK_FALSE(sim.water_height(0, 0));
    CHECK_FALSE(sim.grid().passable(MoverClass::Boat, 0, 0));
}
