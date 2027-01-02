#include "sim_test_maps.hpp"

#include "simulation_fixture.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>
#include <vector>

using namespace oe;
using namespace oe::sim;

using oe::sim::test::placed;
using oe::sim::test::position_of;
using oe::sim::test::run_until_idle;
using oe::sim::test::last_finished;

TEST_CASE("simulation: a vehicle drives along the streets to a clicked point") {
    auto map = test::cross_map();
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1400, -60, 0}));
    Simulation sim(map, {});
    const ObjectId car{7};
    REQUIRE(sim.world().mover(car));
    CHECK(sim.world().mover(car)->vehicle_like());

    sim.submit(cmd::MoveTo{car, {800, 900, 0}});
    sim.tick();
    REQUIRE(sim.world().mover(car)->route.size() >= 3); // planned along the road
    bool finished = false, success = false;
    float max_speed = 0;
    for (int i = 0; i < 60 * 20 && !finished; ++i) {
        sim.tick();
        max_speed = std::max(max_speed, sim.world().mover(car)->speed);
        if (const auto* f = last_finished(sim)) {
            finished = true;
            success = f->success;
        }
    }
    CHECK(finished);
    CHECK(success);
    CHECK(max_speed > 200);
    CHECK(distance_xy(position_of(sim, car), {800, 900, 0}) < 150);
}

TEST_CASE("simulation: a vehicle can drive in from a staging road outside the playable area") {
    auto map = test::flat_map();
    test::add_street(map, {{-1850, 0, 0}, {0, 0, 0}, {1800, 0, 0}}, 180);
    map.cell_grid.resize(256 * 256);
    for (int row = 0; row < 256; ++row) {
        std::fill_n(map.cell_grid.begin() + row * 256, 128, 255); // west of the boundary
    }
    const ObjectId engine{7};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, engine.value, {-1600, -70, 0}));
    Simulation sim(map, {});
    sim.execute(cmd::MoveTo{engine, {1400, -70, 0}});
    for (int i = 0; i < 40; ++i) sim.tick();
    CHECK(position_of(sim, engine).x > -1250);
    CHECK(run_until_idle(sim, engine, 15));
    CHECK(position_of(sim, engine).x > 1100);
}

TEST_CASE("simulation: a blocked final approach preserves the street around a block") {
    auto map = test::flat_map();
    test::add_street(map, {{-1600, -800, 0}, {1500, -800, 0}, {1500, 800, 0}, {-1600, 800, 0}}, 150);
    const ObjectId car{7};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1200, -800, 0}));
    // The final turn off the upper street is blocked. Open ground across the block
    // would be shorter, but the road around the east side should still be used.
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 8, {-1200, 475, 0}));
    Simulation sim(map, {});
    sim.submit(cmd::MoveTo{car, {-1200, 150, 0}});
    sim.tick();
    const auto& route = sim.world().mover(car)->route;
    REQUIRE(route.size() >= 4);
    CHECK(std::any_of(route.begin(), route.end(), [](const Waypoint& point) {
        return point.position.x > 1400 && point.position.y > 700 && point.half_width > 0;
    }));
    CHECK(std::any_of(route.begin(), route.end(), [](const Waypoint& point) {
        return point.position.x < 0 && point.position.y > 700 && point.gear != 0;
    }));
}

TEST_CASE("simulation: a blocked exit can finish on the road for a click just beyond the kerb") {
    auto map = test::flat_map();
    test::add_street(map, {{-1800, 0, 0}, {1800, 0, 0}}, 150);
    const ObjectId car{7};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, car.value, {-1500, -70, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 8, {1000, 0, 0}));
    Simulation sim(map, {});
    const Vec3 goal{1000, 380, 0};
    REQUIRE_FALSE(sim.grid().deck_height(goal.x, goal.y));
    sim.submit(cmd::MoveTo{car, goal});
    sim.tick();
    const auto& route = sim.world().mover(car)->route;
    REQUIRE_FALSE(route.empty());
    const Vec3 end = route.back().position;
    CHECK(distance_xy(end, goal) <= 105);
    CHECK(sim.grid().deck_height(end.x, end.y).has_value());
}

TEST_CASE("simulation: road plans avoid stopped NPCs and only nearby moving traffic") {
    float x = 0;
    bool moving = false;
    SUBCASE("stopped beyond lookahead") {}
    SUBCASE("moving beyond lookahead") { moving = true; }
    SUBCASE("moving nearby") {
        x = -900;
        moving = true;
    }
    auto map = test::flat_map();
    // Too narrow to pass the other vehicle by moving over within the lane.
    test::add_street(map, {{-2000, 0, 0}, {2000, 0, 0}}, 75);
    const ObjectId car{7}, npc{8};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1700, 0, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 8, {x, -75, 0}));
    Simulation sim(map, {});
    if (moving) {
        sim.submit(cmd::MoveTo{npc, {1900, 0, 0}});
        for (int i = 0; i < 20 && sim.world().mover(npc)->speed <= 30; ++i) {
            sim.tick();
        }
        REQUIRE(sim.world().mover(npc)->speed > 30);
    }
    sim.submit(cmd::MoveTo{car, {1700, 0, 0}});
    sim.tick();
    const auto& route = sim.world().mover(car)->route;
    REQUIRE(route.size() >= 2);
    const bool detoured = std::any_of(route.begin(), route.end(), [](const auto& point) {
        return point.gear != 0;
    });
    CHECK(detoured == (!moving || x < 0));
}

TEST_CASE("simulation: hidden buildings and parked vehicles leave the driving path clear") {
    model::Map map;
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {0, 0, 0}));
    map.objects.push_back(placed(model::MapObjectKind::House, 8, {350, 0, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 9, {550, 0, 0}));
    SimSetup setup;
    setup.async_planning = true;
    Simulation sim(map, setup);
    const ObjectId car{7};
    sim.trace_path(car);
    REQUIRE_FALSE(sim.path_live().obstacles.empty());
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::SetHidden{ObjectId{8}, true});
    sim.submit(cmd::SetHidden{ObjectId{9}, true});
    sim.submit(cmd::MoveTo{car, {700, 0, 0}});
    sim.tick();
    CHECK(sim.path_live().obstacles.empty());
    CHECK(sim.world().mover(car)->planning == 0);
    REQUIRE(run_until_idle(sim, car, 15));
    CHECK(distance_xy(position_of(sim, car), {700, 0, 0}) < 150);
    sim.execute(cmd::SetHidden{ObjectId{8}, false});
    CHECK_FALSE(sim.path_live().obstacles.empty());
}

TEST_CASE("simulation: a replacement road order wins on its own planning tick") {
    auto map = test::cross_map();
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1400, -60, 0}));
    SimSetup setup;
    setup.async_planning = true;
    SUBCASE("networked: retain the six tick deadline") { setup.multiplayer = true; }
    SUBCASE("local: accept the replacement next tick") { setup.multiplayer = false; }
    Simulation sim(map, setup);
    const ObjectId car{7};
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.trace_path(car);
    sim.submit(cmd::MoveTo{car, {800, 900, 0}});
    sim.tick();
    const auto first = sim.world().mover(car)->planning;
    REQUIRE(first != 0);

    const Vec3 target{800, -900, 0};
    sim.submit(cmd::MoveTo{car, target});
    sim.tick();
    const auto second = sim.world().mover(car)->planning;
    REQUIRE(second != 0);
    REQUIRE(second != first);
    for (int i = 0; i < (setup.multiplayer ? 5 : 0); ++i) {
        sim.tick();
        CHECK(sim.world().mover(car)->planning == second);
    }
    sim.tick();
    CHECK(sim.world().mover(car)->planning == 0);
    CHECK(sim.world().mover(car)->route.size() >= 3);
    REQUIRE(run_until_idle(sim, car, 60));
    CHECK(distance_xy(position_of(sim, car), target) < 150);
}

TEST_CASE("simulation: a local order in the current lane pulls away promptly and redirects without weaving") {
    auto map = test::flat_map();
    test::add_street(map, {{-1900, 0, 0}, {0, 0, 0}, {1900, 0, 0}}, 150);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1800, -150, 0}));
    SimSetup setup;
    setup.async_planning = true;
    Simulation sim(map, setup);
    const ObjectId car{7};
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::SetMaxSpeed{car, 600});
    sim.submit(cmd::MoveTo{car, {800, -150, 0}});
    const Vec3 target{1800, -150, 0};
    float drift = 0, peak = 0;
    for (int tick = 0; tick < 200; ++tick) {
        if (tick == 30) sim.submit(cmd::MoveTo{car, target});
        sim.tick();
        const Mover& m = *sim.world().mover(car);
        if (tick == 1) CHECK(m.speed > 0);
        if (tick == 12 || tick == 30 || tick == 31) CHECK(m.speed > 550);
        drift = std::max(drift, std::abs(position_of(sim, car).y + 150));
        peak = std::max(peak, m.speed);
        if (m.actions.empty()) break;
    }
    CHECK(peak <= 600);
    CHECK(drift < 2);
    CHECK(sim.world().mover(car)->actions.empty());
    CHECK(distance_xy(position_of(sim, car), target) < 30);
}

TEST_CASE("simulation: a vehicle without streets drives straight over open ground") {
    Simulation sim(SimSetup{});
    sim.submit(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0}, 0, kNoPlayer});
    sim.tick();
    const ObjectId car = sim.world().find_by_name("CAR");
    REQUIRE(car);
    sim.submit(cmd::MoveTo{car, {600, 0, 0}});
    CHECK(run_until_idle(sim, car, 20));
    CHECK(distance_xy(position_of(sim, car), {600, 0, 0}) < 50);
}

TEST_CASE("simulation: a stopped car near the destination does not cancel the street route") {
    float start = -1700;
    SUBCASE("distant traffic") {}
    SUBCASE("traffic inside the lane check") { start = -300; }
    auto map = test::flat_map();
    test::add_street(map, {{-2000, 0, 0}, {2000, 0, 0}}, 150);
    const ObjectId car{7}, parked{8};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {start, 0, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 8, {1700, -150, 0}));
    Simulation sim(map, {});
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::MoveTo{car, {1700, 0, 0}});
    sim.tick();
    const auto& route = sim.world().mover(car)->route;
    REQUIRE(route.size() >= 2);
    CHECK(route.back().position.x > 1600);
    sim.submit(cmd::SetHidden{parked, true});
    REQUIRE(run_until_idle(sim, car, 30));
    CHECK(position_of(sim, car).x > 1600);
}

TEST_CASE("simulation: a clear target behind a vehicle at a junction uses direct reverse") {
    auto map = test::cross_map();
    const ObjectId car{7};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {100, 0, 0}));
    Simulation sim(map, {});
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::MoveTo{car, {-900, 0, 0}});
    sim.tick();
    const Mover* m = sim.world().mover(car);
    REQUIRE(m->route.size() == 2);
    CHECK(m->speed < 0);
    REQUIRE(run_until_idle(sim, car, 20));
    CHECK(distance_xy(position_of(sim, car), {-900, 0, 0}) < 50);
}

TEST_CASE("simulation: a vehicle reverses around a new blockage and rejoins its street") {
    auto map = test::flat_map();
    test::add_street(map, {{-2000, 0, 0}, {2000, 0, 0}}, 150);
    const ObjectId car{7}, parked{8};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1200, -75, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 8, {-945, -75, 0}));
    SimSetup setup;
    SUBCASE("inline") {}
    SUBCASE("route worker") { setup.async_planning = true; }
    Simulation sim(map, setup);
    sim.trace_path(car);
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::SetHidden{parked, true});
    const Vec3 goal{1700, 0, 0};
    sim.submit(cmd::MoveTo{car, goal});
    sim.tick();
    const Mover* m = sim.world().mover(car);
    for (int i = 0; i < 10 && m->planning; ++i) {
        sim.tick();
    }
    REQUIRE(m->planning == 0);
    sim.submit(cmd::SetHidden{parked, false});
    bool reversed = false, rejoined = false;
    for (int i = 0; i < 600 && !m->actions.empty(); ++i) {
        sim.tick();
        REQUIRE(sim.driving_stats().phasings == 0);
        REQUIRE(sim.driving_stats().ghosts == 0);
        reversed |= m->speed < 0 && position_of(sim, car).x < -1230;
        if (reversed && m->next > 0 && m->next < m->route.size()) {
            rejoined |= m->route[m->next - 1].half_width > 0 && position_of(sim, car).x > 0;
        }
    }
    CHECK(reversed);
    CHECK(rejoined);
    REQUIRE(sim.traced_plans().size() >= 2);
    CHECK(sim.traced_plans().back().explored_total > 0);
    CHECK(m->actions.empty());
    // A click on the street centre ends in the right lane (half the road half-width).
    CHECK(distance_xy(position_of(sim, car), {goal.x, -150, 0}) < 40);
}

TEST_CASE("simulation: shared vehicle orders reserve a line and close a diverted unit's gap") {
    auto map = test::flat_map();
    test::add_street(map, {{-2000, 0, 0}, {2000, 0, 0}}, 150);
    const ObjectId first{7}, middle{8}, last{9};
    for (const auto id : {first, middle, last}) {
        const float x = -700 - 500 * static_cast<float>(id.value - first.value);
        map.objects.push_back(placed(model::MapObjectKind::Vehicle, id.value, {x, -150, 0}));
    }
    Simulation sim(map, {});
    const Vec3 goal{1600, 0, 0};
    SUBCASE("separate dispatches use the shoulder") {
        for (const auto id : {first, middle, last}) sim.submit(cmd::MoveTo{id, goal});
    }
    SUBCASE("a group keeps its line with shoulders disabled") {
        model::ConfigSetting option;
        option.key = "oe.park_on_shoulders";
        sim.declare_config({option});
        sim.submit(cmd::MoveGroup{{first, middle, last}, goal});
    }
    sim.tick();
    const auto slot = [&](ObjectId id) { return sim.world().mover(id)->parking.point; };
    const Vec3 gap = slot(middle);
    CHECK(slot(first).x > gap.x + 240);
    CHECK(slot(last).x < gap.x - 240);
    CHECK(slot(first).y == gap.y);
    CHECK(slot(last).y == gap.y);
    if (sim.world().config().empty()) CHECK(gap.y < -150);
    else CHECK(gap.y == 0);
    sim.submit(cmd::MoveTo{middle, {-1500, 1000, 0}});
    for (int i = 0; i < 10; ++i) sim.tick();
    CHECK(distance_xy(slot(last), gap) < 1);
    for (int i = 0; i < 900; ++i) sim.tick();
    CHECK(sim.world().mover(first)->actions.empty());
    CHECK(sim.world().mover(last)->actions.empty());
    CHECK(distance_xy(position_of(sim, first), position_of(sim, last)) > 240);
    CHECK(std::abs(position_of(sim, last).x - gap.x) < 100);
    if (sim.world().config().empty()) CHECK(position_of(sim, last).y < -170);
}

TEST_CASE("simulation: a blocked line of vehicles does not send the next arrival blocks away") {
    auto map = test::flat_map();
    test::add_street(map, {{-2000, 0, 0}, {2000, 0, 0}}, 50);
    const ObjectId car{7};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, car.value, {-1500, -900, 0}));
    std::uint32_t id = 8;
    for (float x = -1600; x <= 0; x += 400)
        map.objects.push_back(placed(model::MapObjectKind::Vehicle, id++, {x, 0, 0}));
    SUBCASE("room ahead of the click") {}
    SUBCASE("both ends blocked") {
        for (float x = 400; x <= 1600; x += 400)
            map.objects.push_back(placed(model::MapObjectKind::Vehicle, id++, {x, 0, 0}));
    }
    Simulation sim(map, {});
    sim.submit(cmd::MoveTo{car, {}});
    sim.tick();
    const auto point = sim.world().mover(car)->parking.point;
    CHECK(distance_xy(point, {}) > 240);
    CHECK(distance_xy(point, {}) < 800);
}

TEST_CASE("simulation: a vehicle sent beside a street parks parallel to it") {
    auto map = test::flat_map();
    // Short pieces, as the maps draw them: the last one alone is no room for a lane change.
    std::vector<Vec3> points;
    for (float x = -2000; x <= 2000; x += 160) points.push_back({x, 0, 0});
    test::add_street(map, points, 300);
    const ObjectId car{7};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, car.value, {-1600, -150, 0}));
    float y = 0;
    SUBCASE("in the lane") { y = -150; }
    SUBCASE("at the kerb") { y = -260; }
    SUBCASE("beside the road") { y = -340; }
    SUBCASE("on the other side") { y = 200; }
    Simulation sim(map, {});
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::MoveTo{car, {900, y, 0}});
    sim.tick();
    CHECK(run_until_idle(sim, car, 30));
    CAPTURE(y);
    CAPTURE(position_of(sim, car).x);
    CAPTURE(position_of(sim, car).y);
    CAPTURE(sim.world().mover(car)->heading);
    CHECK(std::abs(std::sin(sim.world().mover(car)->heading)) < 0.09f); // within 5 degrees
    CHECK(distance_xy(position_of(sim, car), {900, y, 0}) < 80);
}

TEST_CASE("simulation: a blocked parking place beside a street preserves the way along the streets") {
    auto map = test::flat_map();
    test::add_street(map, {{-1600, -800, 0}, {1500, -800, 0}, {1500, 800, 0}, {-1600, 800, 0}}, 150);
    const ObjectId car{7};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, car.value, {-1200, -800, 0}));
    // Just off the upper street, near enough to park along it. A car stands where it would roll up.
    const Vec3 target{-1200, 620, 0};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 8, {-960, 620, 0}));
    SUBCASE("the place can be reached another way") {}
    SUBCASE("the place is shut in") {
        std::uint32_t id = 9;
        for (float x = -1500; x <= -900; x += 100) {
            for (const float y : {380.f, 760.f}) map.objects.push_back(placed(model::MapObjectKind::Vehicle, id++, {x, y, 0}));
        }
        for (const float y : {500.f, 620.f}) map.objects.push_back(placed(model::MapObjectKind::Vehicle, id++, {-1500, y, 0}));
    }
    Simulation sim(map, {});
    sim.trace_path(car);
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::MoveTo{car, target});
    sim.tick();
    REQUIRE_FALSE(sim.traced_plans().empty());
    std::string log;
    for (const auto& line : sim.traced_plans().back().log) log += line + "\n";
    CAPTURE(log);
    const auto& route = sim.world().mover(car)->route;
    REQUIRE(route.size() >= 4);
    // Round the block by the streets, not across it from where the car stands.
    CHECK(std::any_of(route.begin(), route.end(), [](const Waypoint& point) {
        return point.position.x > 1400 && point.position.y > 700 && point.half_width > 0;
    }));
    // Never farther from the target than the street beside it, but for a queue on the street itself.
    CHECK(distance_xy(route.back().position, target) < 700);
}

TEST_CASE("simulation: a vehicle back up to speed after a queue keeps driving to its goal") {
    auto map = test::flat_map();
    const ObjectId car{7}, parked{8};
    const Vec3 goal{1000, 0, 0};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, car.value, {}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, parked.value, goal));
    Simulation sim(map, {});
    // Occupy the destination after the route is planned, so recovery cannot park there either.
    sim.submit(cmd::SetHidden{parked, true});
    sim.submit(cmd::SetMaxSpeed{car, 60});
    sim.submit(cmd::MoveTo{car, goal});
    sim.tick();
    sim.submit(cmd::SetHidden{parked, false});
    for (int i = 0; i < static_cast<int>(8 / sim.dt()); ++i) sim.tick();
    REQUIRE(sim.world().mover(car)->jam_time > 4);
    REQUIRE(distance_xy(position_of(sim, car), goal) > 400);

    sim.submit(cmd::SetHidden{parked, true});
    sim.submit(cmd::SetMaxSpeed{car, 300});
    for (int i = 0; i < 100 && distance_xy(position_of(sim, car), goal) >= 400; ++i) sim.tick();
    REQUIRE(distance_xy(position_of(sim, car), goal) < 400);
    REQUIRE(sim.world().mover(car)->jam_time > 4);
    REQUIRE(sim.world().mover(car)->speed >= 100);
    sim.tick();
    CHECK_FALSE(sim.world().mover(car)->actions.empty());
    REQUIRE(run_until_idle(sim, car, 10));
    CHECK(distance_xy(position_of(sim, car), goal) < 100);
}

TEST_CASE("simulation: a vehicle stuck just short of its goal gives up there") {
    Simulation sim(SimSetup{});
    sim.submit(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0}, 0, kNoPlayer});
    sim.submit(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "parked", {1500, 0, 0}, 0, kNoPlayer});
    sim.tick();
    const ObjectId car = sim.world().find_by_name("CAR");
    const ObjectId parked = sim.world().find_by_name("PARKED");
    REQUIRE(car);
    REQUIRE(parked);
    sim.submit(cmd::MoveTo{car, {1500, 0, 0}}); // the spot is taken
    CHECK(run_until_idle(sim, car, 20));
    const auto* f = last_finished(sim);
    REQUIRE(f != nullptr);
    CHECK(f->success);
    const float left = distance_xy(position_of(sim, car), {1500, 0, 0});
    CHECK(left < 800);
    CHECK(left > 100); // stopped clear of it, not driven through
    CHECK(distance_xy(position_of(sim, parked), {1500, 0, 0}) < 1);
}

TEST_CASE("simulation: the traced unit's route searches are recorded") {
    auto map = test::cross_map();
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1400, -60, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Person, 8, {-500, -500, 0}));
    Simulation sim(map, {});
    const ObjectId car{7}, person{8};

    sim.submit(cmd::MoveTo{car, {800, 900, 0}}); // not traced: nothing recorded
    sim.tick();
    CHECK(sim.traced_plans().empty());

    sim.trace_path(car);
    sim.submit(cmd::MoveTo{car, {-800, 900, 0}});
    sim.tick();
    REQUIRE_FALSE(sim.traced_plans().empty());
    const PathPlan& drive = sim.traced_plans().back();
    CHECK(drive.planner == PathPlanner::Vehicle);
    CHECK(drive.ok);
    CHECK_FALSE(drive.log.empty());
    CHECK(drive.route.size() == sim.world().mover(car)->route.size());
    const PathLive live = sim.path_live();
    CHECK(live.exists);
    CHECK(live.vehicle);
    CHECK(live.length > 0);

    sim.trace_path(person); // another unit: the old plans go
    CHECK(sim.traced_plans().empty());
    sim.submit(cmd::MoveTo{person, {600, -500, 0}});
    sim.tick();
    REQUIRE_FALSE(sim.traced_plans().empty());
    CHECK(sim.traced_plans().back().planner == PathPlanner::Walk);
    CHECK(sim.traced_plans().back().ok);

    sim.trace_path(kNoObject);
    CHECK_FALSE(sim.path_live().exists);
}

TEST_CASE("simulation: dispatch checks both vehicle footprints before the first tick") {
    SimSetup setup;
    setup.vehicle_sizes["truck"] = {600, 150};
    Simulation sim(setup);
    CHECK(sim.entry_clear("truck", {}, 0));
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "", {440, 0, 0}, 0, kNoPlayer});
    CHECK_FALSE(sim.entry_clear("truck", {}, 0));
    CHECK(sim.entry_clear("truck", {}, 1.5707963f));
    CHECK_FALSE(sim.entry_clear("", {440, 0, 0}, 0));
}

TEST_CASE("simulation: scripted arrivals join a street beyond the playable boundary") {
    auto map = test::cross_map();
    test::set_area(map, 0, 0, 53, 255, 255);
    const Vec3 marker{-1700, -60, 0}, target{800, 900, 0};
    const ObjectId car{7};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, marker));
    Simulation sim(map, {});
    REQUIRE_FALSE(sim.place_free(car, marker, 0));
    REQUIRE(sim.nearest_free_place(car, marker, 0, 100) == marker);
    SUBCASE("a second vehicle cannot stage on top of the first") {
        const auto second = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "", {}, 0, kNoPlayer});
        CHECK_FALSE(sim.nearest_free_place(second, marker, 0, 100));
        return;
    }
    SUBCASE("already past the terrain edge") {
        sim.execute(cmd::SetPosition{car, {-2450, -60, 0}});
    }
    SUBCASE("at the marker") {}
    const auto start = position_of(sim, car);
    sim.submit(cmd::MoveTo{car, target});
    sim.tick();
    CHECK(distance_xy(start, position_of(sim, car)) < 50);
    REQUIRE(run_until_idle(sim, car, 30));
    CHECK(distance_xy(position_of(sim, car), target) < 150);
}

TEST_CASE("simulation: a scripted arrival follows a street split outside navigation") {
    auto map = test::flat_map();
    test::set_area(map, 0, 0, 53, 255, 255);
    test::add_street(map, {{-2000, 0, 0}, {-1600, 0, 0}, {-1200, 0, 0}, {-1100, 0, 0}, {1500, 0, 0}}, 120);
    const Vec3 marker{-1800, -300, 0}, target{900, 0, 0};
    const ObjectId car{7};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, marker));
    Simulation sim(map, {});
    REQUIRE(sim.nearest_free_place(car, marker, 0, 100) == marker);
    SUBCASE("two vehicles sharing a marker have separate places and take turns entering") {
        const auto second = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "", marker, 0, kNoPlayer});
        const auto beside = sim.nearest_free_place(second, marker, 0, 500);
        REQUIRE(beside);
        REQUIRE(distance_xy(*beside, marker) > 100);
        sim.execute(cmd::SetPosition{second, *beside});
        sim.submit(cmd::MoveTo{car, target});
        sim.submit(cmd::MoveTo{second, {100, 0, 0}});
        for (int i = 0; i < 10; ++i) sim.tick();
        CHECK(distance_xy(position_of(sim, car), marker) > 1);
        CHECK(distance_xy(position_of(sim, second), *beside) < 1);
        for (int i = 0; i < 500; ++i) sim.tick();
        CHECK(position_of(sim, car).x > 500);
        CHECK(position_of(sim, second).x > -300);
        return;
    }
    SUBCASE("single vehicle") {}
    sim.submit(cmd::MoveTo{car, target});
    REQUIRE(run_until_idle(sim, car, 30));
    CHECK(distance_xy(position_of(sim, car), target) < 150);
}

TEST_CASE("simulation: a vehicle follows its off-map entry lane before joining the streets") {
    auto map = test::cross_map();
    const Vec3 spawn{-3200, -60, 0}, entry{-1400, -60, 0};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, spawn));
    SimSetup setup;
    setup.entry_lanes.emplace_back(spawn, entry);
    Simulation sim(map, setup);
    const ObjectId car{7};
    sim.submit(cmd::MoveTo{car, entry});
    sim.tick();
    CHECK(position_of(sim, car).x < -2048); // drives in, without teleporting
    SUBCASE("change the trailer destination while still entering") {
        const Vec3 ramp{800, 900, 0};
        sim.execute(cmd::MoveTo{car, {700, 0, 0}, ActionInsert::Append});
        sim.execute(cmd::MoveTo{car, ramp});
        const auto& orders = sim.world().mover(car)->actions;
        REQUIRE(orders.size() == 2);
        CHECK(orders.front().target == entry);
        CHECK(orders.back().target == ramp);
        REQUIRE(run_until_idle(sim, car, 30));
        CHECK(distance_xy(position_of(sim, car), ramp) < 150);
        return;
    }
    SUBCASE("choose a destination after arrival") {}
    REQUIRE(run_until_idle(sim, car, 15));
    CHECK(distance_xy(position_of(sim, car), entry) < 60);

    sim.submit(cmd::MoveTo{car, {800, 900, 0}});
    sim.tick();
    CHECK(sim.world().mover(car)->route.size() >= 3); // back on the road network
}

TEST_CASE("simulation: gridlocked driving vehicles pass through after jam timeout") {
    auto map = test::flat_map();
    model::MapEntity path_a, path_b;
    path_a.name = "road_a";
    path_a.kind = model::MapEntityKind::Path;
    path_a.points = {{-1800, 0, 0}, {1800, 0, 0}};
    path_a.widths = {0};
    path_b.name = "road_b";
    path_b.kind = model::MapEntityKind::Path;
    path_b.points = {{1800, 0, 0}, {-1800, 0, 0}};
    path_b.widths = {0};
    map.entities.push_back(path_a);
    map.entities.push_back(path_b);
    auto va = placed(model::MapObjectKind::Vehicle, 1, {-400, 0, 0}, 0);
    va.name = "a";
    va.prototype = "car";
    auto vb = placed(model::MapObjectKind::Vehicle, 2, {400, 0, 0}, kPi);
    vb.name = "b";
    vb.prototype = "car";
    map.objects.push_back(va);
    map.objects.push_back(vb);
    std::uint32_t wall_id = 10;
    for (const float x : {-250.f, 0.f, 250.f}) {
        for (const float y : {-150.f, 150.f}) {
            auto w = placed(model::MapObjectKind::Vehicle, wall_id++, {x, y, 0}, 0);
            w.prototype = "car";
            map.objects.push_back(w);
        }
    }
    SimSetup setup;
    setup.vehicle_sizes["car"] = {240, 110};
    bool players = false;
    SUBCASE("traffic passes through") {}
    SUBCASE("players' vehicles stay solid without the unstuck setting") {
        players = true;
        setup.unstuck_player_vehicles = false;
    }
    Simulation sim(map, setup);
    const ObjectId a{1}, b{2};
    if (players) {
        sim.execute(cmd::SetOwner{a, PlayerId{1}});
        sim.execute(cmd::SetOwner{b, PlayerId{1}});
    }
    sim.execute(cmd::FollowPath{a, "road_a"});
    sim.execute(cmd::FollowPath{b, "road_b"});
    // A player patrol can plan a detour around the parked cars even with
    // unstuck disabled. Check actual contact throughout the manoeuvre.
    bool crossed_through = false;
    const auto body = [&](ObjectId id) {
        const auto& m = *sim.world().mover(id);
        const auto p = position_of(sim, id);
        return Obstacle{p.x, p.y, m.params.length / 2, m.params.width / 2, m.heading, 0, 150, id};
    };
    for (int i = 0; i < 20 * 40; ++i) {
        sim.tick();
        crossed_through |= overlaps(body(a), body(b));
        for (std::uint32_t j = 10; j < wall_id; ++j) {
            REQUIRE_FALSE(overlaps(body(a), body(ObjectId{j})));
            REQUIRE_FALSE(overlaps(body(b), body(ObjectId{j})));
        }
    }
    CHECK((sim.driving_stats().ghosts > 0) == !players);
    CHECK(crossed_through == !players);
    CHECK(position_of(sim, a).x > 800);
    CHECK(position_of(sim, b).x < -800);
}

TEST_CASE("simulation: a boxed-in player vehicle drives through only with the unstuck setting") {
    SimSetup setup;
    bool unstuck = false;
    SUBCASE("off") {}
    SUBCASE("on") { unstuck = true; }
    setup.unstuck_player_vehicles = unstuck;
    Simulation sim(setup);
    sim.submit(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0}, 0, kNoPlayer});
    // Cars are 240 by 110: a box with no gap to leave by.
    for (const Vec3 at : {Vec3{250, 0, 0}, Vec3{250, 120, 0}, Vec3{250, -120, 0}, Vec3{-250, 0, 0},
                          Vec3{-250, 120, 0}, Vec3{-250, -120, 0}, Vec3{0, 120, 0}, Vec3{0, -120, 0}}) {
        sim.submit(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "parked", at, 0, kNoPlayer});
    }
    sim.tick();
    const ObjectId car = sim.world().find_by_name("CAR");
    REQUIRE(car);
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::MoveTo{car, {3000, 0, 0}});
    for (int i = 0; i < 20 * 90; ++i) sim.tick();
    CHECK((position_of(sim, car).x > 2000) == unstuck);
    CHECK((sim.driving_stats().phasings > 0) == unstuck);
}

TEST_CASE("simulation: assigning a track runs the locomotive without a separate path action") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "rail";
    path.kind = model::MapEntityKind::Path;
    path.points = {{0, 0, 10}, {1000, 0, 20}, {2000, 0, 30}};
    map.entities.push_back(path);
    Simulation sim(map, SimSetup{});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "engine", {1800, 300, 0}, 0, kNoPlayer});
    const auto id = sim.world().find_by_name("engine");
    sim.execute(cmd::SetMoverClass{id, static_cast<std::uint8_t>(MoverClass::TrackVehicle)});
    sim.execute(cmd::SetMaxSpeed{id, 125});
    sim.execute(cmd::SetObjectPath{id, "rail", {500, cmd::PathDirection::Forward}});
    for (int i = 0; i < 20; ++i) sim.tick();
    CHECK(position_of(sim, id).x == doctest::Approx(500));
    CHECK(position_of(sim, id).z == doctest::Approx(15));
    CHECK(sim.world().mover(id)->params.max_speed == 125);
    sim.execute(cmd::SetPathPaused{id, true});
    sim.tick();
    CHECK(position_of(sim, id).x == doctest::Approx(500));
    sim.execute(cmd::SetObjectPath{id, ""});
    sim.execute(cmd::SetPathPaused{id, false});
    sim.tick();
    CHECK(position_of(sim, id).x == doctest::Approx(500));
    sim.execute(cmd::SetObjectPath{id, "rail", {500, cmd::PathDirection::Backward}});
    sim.tick();
    CHECK(position_of(sim, id).x == doctest::Approx(1975));
    REQUIRE(run_until_idle(sim, id, 5));
    CHECK(position_of(sim, id).x == doctest::Approx(0));
}

TEST_CASE("simulation: an inserted action does not send a track run back to its start") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "rail";
    path.kind = model::MapEntityKind::Path;
    path.points = {{0, 0, 10}, {1000, 0, 20}, {2000, 0, 30}};
    map.entities.push_back(path);
    Simulation sim(map, SimSetup{});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "engine", {0, 0, 0}, 0, kNoPlayer});
    const auto id = sim.world().find_by_name("engine");
    sim.execute(cmd::SetMoverClass{id, static_cast<std::uint8_t>(MoverClass::TrackVehicle)});
    sim.execute(cmd::SetMaxSpeed{id, 500});
    sim.execute(cmd::SetObjectPath{id, "rail", {500, cmd::PathDirection::Forward}});
    for (int i = 0; i < 40; ++i) sim.tick();
    const float before = position_of(sim, id).x;
    REQUIRE(before > 500);
    sim.execute(cmd::Wait{id, 0.2f, ActionInsert::Insert});
    for (int i = 0; i < 20; ++i) sim.tick();
    CHECK(position_of(sim, id).x >= before);
}

TEST_CASE("simulation: a player unit bypasses a long queue that formed after dispatch") {
    SimSetup setup;
    setup.unstuck_player_vehicles = false;
    setup.async_planning = true;
    Simulation sim(setup);
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "unit", {}, 0, PlayerId{1}});
    const auto id = sim.world().find_by_name("unit");
    sim.execute(cmd::MoveTo{id, {8000, 0, 0}});
    for (int i = 0; i < 20; ++i) sim.tick();
    for (int i = 0; i < 12; ++i) {
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "queue", {800.f + 270.f * static_cast<float>(i), 0, 0}, 0, kNoPlayer});
    }
    float lateral = 0;
    for (int i = 0; i < 20 * 45; ++i) {
        sim.tick();
        lateral = std::max(lateral, std::abs(position_of(sim, id).y));
    }
    CHECK(lateral > 110);
    CHECK(position_of(sim, id).x > 7500);
    CHECK(sim.driving_stats().phasings == 0);
}

TEST_CASE("simulation: a stolen car carries the radar marker and detours on its escape path") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "escape";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1600, 0, 0}, {0, 0, 0}, {1600, 0, 0}};
    map.entities.push_back(path);
    // A nearby signal on a different street must not suppress recovery indefinitely.
    for (int i = 0; i < 2; ++i) {
        model::MapEntity line;
        line.kind = model::MapEntityKind::VirtualObject;
        line.name = "traffic_1_" + std::to_string(i);
        line.area.emplace();
        const float y = i == 0 ? 900.f : 1100.f;
        line.area->points = {{-900, y, 0}, {-500, y, 0}, {-500, y + 20, 0}, {-900, y + 20, 0}};
        map.entities.push_back(line);
    }
    Simulation sim(map, {});
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "car", path.points.front(), 0, kNoPlayer});
    const auto thief = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "driver", path.points.front(), 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "parked", {-600, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::SetMaxPassengers{car, 1});
    sim.execute(cmd::AddPassenger{car, thief});
    Snapshot snap;
    const auto marked = [&] {
        sim.write_snapshot(snap);
        return (snap.find(car)->flags & kFleeingSuspect) != 0;
    };
    CHECK_FALSE(marked());
    sim.execute(cmd::SetVehicleRole{car, 28});
    sim.execute(cmd::SetObjectPath{car, "escape"});
    sim.execute(cmd::FollowPath{car, "escape"});
    CHECK(marked());
    CHECK((snap.find(thief)->flags & kInVehicle) != 0);
    REQUIRE(run_until_idle(sim, car, 35));
    CHECK(marked());
    CHECK(snap.find(car)->position.x > 1300);
    sim.execute(cmd::RemovePassenger{car, thief});
    CHECK_FALSE(marked());
}

TEST_CASE("simulation: a commandable unit reverses out of a tight queue near an unrelated signal") {
    auto map = test::flat_map();
    for (int i = 0; i < 2; ++i) {
        auto& line = map.entities.emplace_back();
        line.kind = model::MapEntityKind::VirtualObject;
        line.name = "traffic_1_" + std::to_string(i);
        const float y = i == 0 ? 900.f : 1100.f;
        line.area.emplace().points = {{-900, y, 0}, {-500, y, 0}, {-500, y + 20, 0}, {-900, y + 20, 0}};
    }
    SimSetup setup;
    setup.unstuck_player_vehicles = false;
    setup.async_planning = true;
    setup.vehicle_sizes["car"] = {260, 110};
    bool patrol = false;
    SUBCASE("move order") {}
    SUBCASE("scripted patrol") { patrol = true; }
    auto& path = map.entities.emplace_back();
    path.name = "patrol";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1000, 0, 0}, {1700, 0, 0}};
    Simulation sim(map, setup);
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "unit", {-1000, 0, 0}, 0, kNoPlayer});
    const auto id = sim.world().find_by_name("unit");
    sim.execute(cmd::SetCommandable{id, true});
    if (patrol) {
        sim.execute(cmd::FollowPath{id, "patrol"});
    } else {
        sim.execute(cmd::MoveTo{id, {1700, 0, 0}});
    }
    for (int i = 0; i < 10; ++i) sim.tick();
    const auto start = position_of(sim, id);
    for (int i = 0; i < 5; ++i) {
        const auto pos = start + Vec3{270 + 280.f * static_cast<float>(i), 0, 0};
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "queue", pos, 0, kNoPlayer});
    }
    bool reversed = false;
    float lateral = 0;
    for (int i = 0; i < 500; ++i) {
        sim.tick();
        reversed |= sim.world().mover(id)->speed < 0;
        lateral = std::max(lateral, std::abs(position_of(sim, id).y));
        if (sim.world().mover(id)->actions.empty()) break;
    }
    CHECK(reversed);
    CHECK(lateral > 110);
    CHECK(position_of(sim, id).x > 1450);
    CHECK(sim.driving_stats().phasings == 0);
}

TEST_CASE("simulation: a vehicle straddling the playable edge can pull back onto a road") {
    auto map = test::flat_map();
    test::set_area(map, 224, 0, 255, 255, 255); // playable up to x = 1536
    test::add_street(map, {{1900, 0, 0}, {-1900, 0, 0}}, 150);
    SimSetup setup;
    setup.async_planning = true;
    setup.vehicle_sizes["truck"] = {285, 119};
    bool blocked = false, reverse = false;
    SUBCASE("rear outside") {}
    SUBCASE("front outside") { reverse = true; }
    SUBCASE("a parked car blocks the only way in") {
        blocked = true;
        map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {1200, 200, 0}));
    }
    Simulation sim(map, setup);
    const Vec3 start{1480, 200, 0}, goal{-900, 0, 0};
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "truck", "unit", start, reverse ? 0.f : 3.141593f, PlayerId{1}});
    sim.trace_path(car);
    sim.execute(cmd::MoveTo{car, goal});
    sim.tick();
    REQUIRE(sim.world().mover(car)->planning != 0);
    CHECK(sim.traced_plans().empty());
    for (int tick = 0; tick < 10 && sim.world().mover(car)->planning; ++tick) sim.tick();
    REQUIRE(sim.traced_plans().size() == 1);
    const auto& plan = sim.traced_plans().front();
    REQUIRE(plan.ok);
    REQUIRE(plan.route.size() > 2);
    CHECK(plan.route[1].x < start.x);
    if (blocked) {
        for (int tick = 0; tick < 80; ++tick) {
            sim.tick();
            REQUIRE(position_of(sim, car).x >= 1200 + 120 + 142.5f);
        }
        sim.execute(cmd::Remove{ObjectId{7}});
    }
    REQUIRE(run_until_idle(sim, car, 20));
    CHECK(distance_xy(position_of(sim, car), goal) < 220);
}

TEST_CASE("simulation: a vehicle already at its work position needs no road search") {
    auto map = test::cross_map();
    const ObjectId truck{7};
    const Vec3 at{-1200, 400, 0};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, truck.value, at));
    SimSetup setup;
    setup.async_planning = true;
    Simulation sim(map, setup);
    sim.execute(cmd::MoveTo{truck, at});
    sim.tick();
    const auto* mover = sim.world().mover(truck);
    REQUIRE(mover);
    CHECK(mover->planning == 0);
    CHECK(mover->actions.empty());
    CHECK(distance_xy(position_of(sim, truck), at) < 1);
}
