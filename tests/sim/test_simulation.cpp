#include "sim_test_maps.hpp"

#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

model::MapObject placed(model::MapObjectKind kind, std::uint32_t id, Vec3 position, float heading = 0) {
    model::MapObject o;
    o.kind = kind;
    o.id = id;
    o.position = position;
    o.rotation = rotation_z(heading);
    o.bounds = {position - Vec3{120, 55, 0}, position + Vec3{120, 55, 150}};
    return o;
}

Vec3 position_of(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

template <class E> std::size_t count_events(const Simulation& sim) {
    std::size_t n = 0;
    for (const auto& e : sim.events()) {
        n += std::holds_alternative<E>(e);
    }
    return n;
}

// Ticks until `id` has no actions left, at most `seconds`; returns whether it got there.
bool run_until_idle(Simulation& sim, ObjectId id, float seconds) {
    const auto ticks = static_cast<int>(seconds / sim.dt());
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        if (sim.world().mover(id)->actions.empty()) {
            return true;
        }
    }
    return false;
}

const event::ActionFinished* last_finished(const Simulation& sim) {
    for (auto it = sim.events().rbegin(); it != sim.events().rend(); ++it) {
        if (const auto* f = std::get_if<event::ActionFinished>(&*it)) {
            return f;
        }
    }
    return nullptr;
}

} // namespace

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
    for (int i = 0; i < 5; ++i) {
        sim.tick();
        CHECK(sim.world().mover(car)->planning == second);
    }
    sim.tick();
    CHECK(sim.world().mover(car)->planning == 0);
    CHECK(sim.world().mover(car)->route.size() >= 3);
    REQUIRE(run_until_idle(sim, car, 60));
    CHECK(distance_xy(position_of(sim, car), target) < 150);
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

TEST_CASE("simulation: people walk around obstacles to their target") {
    auto map = test::flat_map();
    // A water band across the map with one bridge (a street) at x = 1000.
    test::set_area(map, 0, 120, 255, 135, 253);
    test::add_street(map, {{1000, -500, 0}, {1000, 500, 0}}, 100, "bridge");
    map.objects.push_back(placed(model::MapObjectKind::Person, 3, {-1000, -800, 0}));
    Simulation sim(map, {});
    const ObjectId person{3};
    sim.submit(cmd::MoveTo{person, {-1000, 800, 0}});
    REQUIRE(run_until_idle(sim, person, 120));
    CHECK(last_finished(sim)->success);
    CHECK(distance_xy(position_of(sim, person), {-1000, 800, 0}) < 70);
}

TEST_CASE("simulation: action queue insert modes") {
    Simulation sim(SimSetup{});
    sim.submit(cmd::Spawn{ObjectKind::Person, "", "p", {0, 0, 0}, 0, kNoPlayer});
    sim.tick();
    const ObjectId p = sim.world().find_by_name("p");
    REQUIRE(p);
    auto waits = [&] {
        std::vector<float> v;
        for (const auto& a : sim.world().mover(p)->actions) {
            v.push_back(std::round(a.value));
        }
        return v;
    };
    sim.submit(cmd::Wait{p, 10, ActionInsert::NewList});
    sim.submit(cmd::Wait{p, 20, ActionInsert::Append});
    sim.submit(cmd::Wait{p, 30, ActionInsert::Insert});
    sim.submit(cmd::Wait{p, 40, ActionInsert::InsertAfterFirst});
    sim.submit(cmd::Wait{p, 50, ActionInsert::InsertBeforeLast});
    sim.tick();
    CHECK(waits() == std::vector<float>{30, 40, 10, 50, 20});
    sim.submit(cmd::Wait{p, 60, ActionInsert::ReplaceFirst});
    sim.tick();
    CHECK(waits() == std::vector<float>{60, 40, 10, 50, 20});
    sim.submit(cmd::Wait{p, 1, ActionInsert::NewList});
    sim.tick();
    CHECK(waits() == std::vector<float>{1});
    CHECK(run_until_idle(sim, p, 2));
    sim.submit(cmd::Wait{p, 5});
    sim.submit(cmd::ClearActions{p});
    sim.tick();
    CHECK(sim.world().mover(p)->actions.empty());
}

TEST_CASE("simulation: a mission civilian with placed commands can be selected before promotion") {
    auto map = test::flat_map();
    auto helper = placed(model::MapObjectKind::Person, 7, {});
    helper.commands = {"MoveTo"};
    map.objects.push_back(helper);
    map.objects.push_back(placed(model::MapObjectKind::Person, 8, {500, 0, 0}));
    SimSetup setup;
    SUBCASE("campaign") {
        Simulation sim(map, setup);
        CHECK(sim.selectable_by(kHostPlayer, ObjectId{7}));
        CHECK_FALSE(sim.is_player_unit(ObjectId{7}));
        CHECK_FALSE(sim.selectable_by(kHostPlayer, ObjectId{8}));
        sim.execute(cmd::SetSelectable{ObjectId{7}, false});
        CHECK_FALSE(sim.selectable_by(kHostPlayer, ObjectId{7}));
    }
    SUBCASE("free play") {
        setup.freeplay = true;
        Simulation sim(map, setup);
        CHECK_FALSE(sim.selectable_by(kHostPlayer, ObjectId{7}));
    }
    SUBCASE("multiplayer") {
        setup.multiplayer = true;
        Simulation sim(map, setup);
        CHECK_FALSE(sim.selectable_by(kHostPlayer, ObjectId{7}));
    }
}

TEST_CASE("simulation: everyone can inspect a map control until a player is assigned") {
    SimSetup setup;
    setup.multiplayer = true;
    setup.policy = ControlPolicy::Owner;
    setup.units["desk"].type = 7;
    auto map = test::cross_map();
    auto desk = placed(model::MapObjectKind::Vehicle, 7, {});
    desk.prototype = "desk";
    desk.commands = {"StartShift"};
    map.objects.push_back(desk);
    auto wreck = placed(model::MapObjectKind::Vehicle, 8, {500, 0, 0});
    wreck.commands = {"AccidentMarker"};
    map.objects.push_back(wreck);
    Simulation sim(map, setup);
    const ObjectId panel{7};
    const PlayerId guest{2};
    CHECK(sim.may_command(kHostPlayer, panel));
    CHECK_FALSE(sim.may_command(guest, panel));
    CHECK_FALSE(sim.selectable_by(kNoPlayer, panel));
    CHECK_FALSE(sim.selectable_by(kHostPlayer, ObjectId{8}));
    CHECK_FALSE(sim.may_command(kHostPlayer, ObjectId{8}));
    sim.execute(cmd::SetHidden{panel, true});
    CHECK_FALSE(sim.selectable_by(guest, panel));
    sim.execute(cmd::SetHidden{panel, false});
    sim.execute(cmd::SetSelectable{panel, false});
    CHECK_FALSE(sim.selectable_by(guest, panel));
    sim.execute(cmd::SetSelectable{panel, true});
    for (const auto player : {kHostPlayer, guest}) {
        sim.execute(CommandMessage{player, cmd::SetSelected{panel, true}});
        sim.execute(CommandMessage{player, cmd::SetGroup{1, {panel}}});
        CHECK(sim.is_selected(panel, player));
    }

    // Explicit SetPlayerMP(0) makes a private desk even though the owner stays the same.
    sim.execute(cmd::SetOwner{panel, kHostPlayer});
    CHECK(sim.is_selected(panel, kHostPlayer));
    CHECK_FALSE(sim.is_selected(panel, guest));
    CHECK_FALSE(sim.selectable_by(guest, panel));
    Snapshot view;
    sim.write_player(guest, {}, view);
    CHECK(view.groups[0].empty());
    sim.write_snapshot(view);
    REQUIRE(view.find(panel));
    CHECK((view.find(panel)->flags & kPublicSelection) == 0);
    sim.execute(cmd::SetOwner{panel, guest});
    CHECK(sim.may_command(guest, panel));
    CHECK_FALSE(sim.selectable_by(kHostPlayer, panel));
}

TEST_CASE("simulation: who may command what") {
    SimSetup setup;
    setup.policy = ControlPolicy::Owner;
    Simulation sim(setup);
    sim.submit(cmd::Spawn{ObjectKind::Person, "", "mine", {0, 0, 0}, 0, PlayerId{1}});
    sim.submit(cmd::Spawn{ObjectKind::Person, "", "civilian", {100, 0, 0}, 0, kNoPlayer});
    sim.tick();
    CHECK(count_events<event::Spawned>(sim) == 2);
    const ObjectId mine = sim.world().find_by_name("mine"), civilian = sim.world().find_by_name("civilian");

    // Not commandable yet: players are refused, the game is not.
    sim.submit({PlayerId{1}, cmd::MoveTo{mine, {500, 0, 0}}});
    sim.tick();
    CHECK(count_events<event::CommandRejected>(sim) == 1);
    sim.submit(cmd::SetCommandable{mine, true});
    sim.submit(cmd::SetCommandable{civilian, true});
    sim.tick();
    sim.submit({PlayerId{1}, cmd::MoveTo{mine, {500, 0, 0}}});
    sim.submit({PlayerId{2}, cmd::MoveTo{mine, {500, 0, 0}}});       // someone else's unit
    sim.submit({PlayerId{1}, cmd::SetOwner{civilian, PlayerId{1}}}); // only the game
    sim.submit({PlayerId{1}, cmd::MoveTo{ObjectId{999}, {}}});        // no such object
    sim.tick();
    CHECK(count_events<event::CommandRejected>(sim) == 3);
    CHECK_FALSE(sim.world().mover(mine)->actions.empty());

    // With shared control anybody may command any commandable unit.
    Simulation shared(SimSetup{});
    shared.submit(cmd::Spawn{ObjectKind::Person, "", "unit", {0, 0, 0}, 0, PlayerId{1}});
    shared.tick();
    const ObjectId unit = shared.world().find_by_name("unit");
    shared.submit(cmd::SetCommandable{unit, true});
    shared.submit({PlayerId{2}, cmd::MoveTo{unit, {500, 0, 0}}});
    shared.tick();
    CHECK(count_events<event::CommandRejected>(shared) == 0);
}

TEST_CASE("simulation: people get into a vehicle, ride along and get out") {
    Simulation sim(SimSetup{});
    sim.submit(cmd::Spawn{ObjectKind::Vehicle, "", "rtw", {0, 0, 0}, 0, kNoPlayer});
    sim.submit(cmd::Spawn{ObjectKind::Person, "", "medic", {-300, -400, 0}, 0, kNoPlayer});
    sim.tick();
    const ObjectId rtw = sim.world().find_by_name("rtw"), medic = sim.world().find_by_name("medic");
    sim.submit(cmd::EnterVehicle{medic, rtw});
    bool entered = false;
    for (int i = 0; i < 400 && !entered; ++i) {
        sim.tick();
        entered = count_events<event::EnteredVehicle>(sim) == 1;
    }
    REQUIRE(entered);
    const std::uint32_t ms = sim.world().slot(medic);
    CHECK((sim.world().flags(ms) & kInVehicle) != 0);
    CHECK((sim.world().flags(ms) & kHidden) != 0);
    CHECK(sim.world().mover(rtw)->passengers == std::vector<ObjectId>{medic});

    // A person inside may not walk; the vehicle carries it.
    sim.submit(cmd::MoveTo{medic, {0, 500, 0}});
    sim.tick();
    CHECK_FALSE(last_finished(sim)->success);
    sim.submit(cmd::MoveTo{rtw, {700, 0, 0}});
    REQUIRE(run_until_idle(sim, rtw, 20));
    CHECK(distance_xy(position_of(sim, medic), position_of(sim, rtw)) < 1);

    sim.submit(cmd::LeaveVehicle{medic});
    sim.tick();
    CHECK(count_events<event::LeftVehicle>(sim) == 1);
    CHECK((sim.world().flags(ms) & (kHidden | kInVehicle)) == 0);
    CHECK(sim.world().mover(rtw)->passengers.empty());
    const float d = distance_xy(position_of(sim, medic), position_of(sim, rtw));
    CHECK(d > 50);
    CHECK(d < 300);

    // Removing a vehicle removes the people in it.
    sim.submit(cmd::EnterVehicle{medic, rtw});
    for (int i = 0; i < 200 && sim.world().mover(medic)->vehicle == kNoObject; ++i) {
        sim.tick();
    }
    sim.submit(cmd::Remove{rtw});
    sim.tick();
    CHECK_FALSE(sim.world().exists(rtw));
    CHECK_FALSE(sim.world().exists(medic));
}

TEST_CASE("simulation: a group sent to one point spreads out") {
    Simulation sim(SimSetup{});
    std::vector<ObjectId> group;
    for (int i = 0; i < 9; ++i) {
        sim.submit(cmd::Spawn{ObjectKind::Person, "", "p" + std::to_string(i),
                              {-1000, static_cast<float>(i) * 60, 0}, 0, kNoPlayer});
    }
    sim.tick();
    for (int i = 0; i < 9; ++i) {
        group.push_back(sim.world().find_by_name("p" + std::to_string(i)));
    }
    sim.submit(cmd::MoveGroup{group, {500, 0, 0}});
    for (int i = 0; i < 20 * 30; ++i) {
        sim.tick();
    }
    float closest = 1e9f, farthest = 0;
    for (std::size_t i = 0; i < group.size(); ++i) {
        CHECK(sim.world().mover(group[i])->actions.empty());
        farthest = std::max(farthest, distance_xy(position_of(sim, group[i]), {500, 0, 0}));
        for (std::size_t j = i + 1; j < group.size(); ++j) {
            closest = std::min(closest, distance_xy(position_of(sim, group[i]), position_of(sim, group[j])));
        }
    }
    CHECK(closest > 60);
    CHECK(farthest < 300);
}

// KH's demonstration (FOXDemo.script) sends each person to a point of its own with
// PushActionMove; many points are the same or close. People stand side by side, not inside
// each other.
TEST_CASE("simulation: people sent one by one to the same point stand apart") {
    Simulation sim(SimSetup{});
    constexpr int kCount = 12;
    std::vector<ObjectId> crowd;
    for (int i = 0; i < kCount; ++i) {
        const float angle = 0.5f * static_cast<float>(i);
        sim.submit(cmd::Spawn{ObjectKind::Person, "", "c" + std::to_string(i),
                              {800 * std::cos(angle), 800 * std::sin(angle), 0}, 0, kNoPlayer});
    }
    sim.submit(cmd::Spawn{ObjectKind::Person, "", "alone", {3000, 0, 0}, 0, kNoPlayer});
    sim.tick();
    for (int i = 0; i < kCount; ++i) {
        crowd.push_back(sim.world().find_by_name("c" + std::to_string(i)));
    }
    const ObjectId alone = sim.world().find_by_name("alone");
    const Vec3 point{100, 50, 0};
    for (const ObjectId id : crowd) {
        sim.submit(cmd::MoveTo{id, point});
    }
    sim.submit(cmd::MoveTo{alone, {3500, 0, 0}});
    for (int i = 0; i < 20 * 30; ++i) {
        sim.tick();
    }
    float closest = 1e9f, farthest = 0;
    for (std::size_t i = 0; i < crowd.size(); ++i) {
        CHECK(sim.world().mover(crowd[i])->actions.empty());
        farthest = std::max(farthest, distance_xy(position_of(sim, crowd[i]), point));
        for (std::size_t j = i + 1; j < crowd.size(); ++j) {
            closest = std::min(closest, distance_xy(position_of(sim, crowd[i]), position_of(sim, crowd[j])));
        }
    }
    CHECK(closest > 40);
    CHECK(farthest < 150);
    // Somebody already stands on the point: the first one there keeps it.
    CHECK(std::any_of(crowd.begin(), crowd.end(),
                      [&](ObjectId id) { return distance_xy(position_of(sim, id), point) < 1; }));
    // Nobody in the way: exactly where it was sent.
    CHECK(distance_xy(position_of(sim, alone), {3500, 0, 0}) < 1);

    // One more sent onto a person who stands there stops beside them.
    const ObjectId standing = crowd.front();
    sim.submit(cmd::MoveTo{alone, position_of(sim, standing)});
    REQUIRE(run_until_idle(sim, alone, 60));
    for (const ObjectId id : crowd) {
        CHECK(distance_xy(position_of(sim, alone), position_of(sim, id)) > 40);
    }
    CHECK(distance_xy(position_of(sim, alone), position_of(sim, standing)) < 150);
}

TEST_CASE("simulation: vehicles keep moving through gentle map path bends and past a loop start") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.kind = model::MapEntityKind::Path;
    path.name = "patrol";
    path.points = {{-1800, 0, 0}, {-600, 0, 0}, {0, 80, 0}, {600, 80, 0}, {1800, 0, 0}};
    SUBCASE("one-way traffic") { path.path_mode = 0; }
    SUBCASE("player patrol loop") {
        path.path_mode = 2;
        path.points.insert(path.points.end(), {{1800, 1200, 0}, {-1800, 1200, 0}});
    }
    map.entities.push_back(path);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, path.points.front()));
    Simulation sim(map, {});
    const ObjectId car{7};
    if (path.path_mode == 2) {
        sim.submit(cmd::SetOwner{car, PlayerId{1}});
    }
    sim.submit(cmd::FollowPath{car, "patrol"});
    float slowest = 1e9f;
    for (int i = 0; i < 20 * 15; ++i) {
        sim.tick();
        const float x = position_of(sim, car).x;
        if (x > 900) {
            break;
        }
        if (x > -900) {
            slowest = std::min(slowest, sim.world().mover(car)->speed);
        }
    }
    CHECK(position_of(sim, car).x > 900);
    CHECK(slowest > 300);
}

TEST_CASE("simulation: placed objects follow their map path") {
    auto map = test::flat_map();
    model::MapEntity loop;
    loop.kind = model::MapEntityKind::Path;
    loop.name = "Walk_Loop";
    loop.points = {{0, 0, 0}, {400, 0, 0}, {400, 400, 0}, {0, 400, 0}};
    loop.path_mode = 2;
    map.entities.push_back(loop);
    model::MapEntity once = loop;
    once.name = "once";
    once.path_mode = 0;
    map.entities.push_back(once);
    auto walker = placed(model::MapObjectKind::Person, 5, {0, 0, 0});
    walker.path = "walk_loop";
    map.objects.push_back(walker);
    map.objects.push_back(placed(model::MapObjectKind::Person, 6, {0, 0, 0}));

    Simulation sim(map, {});
    const ObjectId a{5}, b{6};
    REQUIRE(sim.world().mover(a)->actions.size() == 1);
    CHECK(sim.world().mover(b)->actions.empty());
    sim.submit(cmd::FollowPath{b, "ONCE"});
    sim.submit(cmd::FollowPath{b, "missing", ActionInsert::Append});
    bool corners[4] = {};
    for (int i = 0; i < 20 * 40; ++i) {
        sim.tick();
        const Vec3 p = position_of(sim, a);
        for (std::size_t k = 0; k < 4; ++k) {
            corners[k] = corners[k] || distance_xy(p, loop.points[k]) < 10;
        }
    }
    CHECK(corners[0]);
    CHECK(corners[1]);
    CHECK(corners[2]);
    CHECK(corners[3]);
    CHECK(sim.world().mover(a)->actions.size() == 1); // a loop goes on
    CHECK(sim.world().mover(b)->actions.empty());     // "once" ended
    CHECK(distance_xy(position_of(sim, b), {0, 400, 0}) < 10);
}

TEST_CASE("simulation: spawn points make traffic that leaves at the end of its path") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.kind = model::MapEntityKind::Path;
    path.name = "Traffic_A";
    path.points = {{0, 0, 0}, {3000, 0, 0}};
    map.entities.push_back(path);
    model::MapEntity spawn;
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.name = "spawn_a";
    spawn.reference = "TRAFFIC_A";
    spawn.points = {{0, 0, 0}};
    spawn.spawn.kind = 1;
    spawn.spawn.interval = 2;
    spawn.spawn.limit = 2;
    spawn.spawns = {{"Mod:Units/Car.e4p", 1}, {"Mod:Units/Never.e4p", 0}};
    map.entities.push_back(spawn);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {1500, 2000, 0})); // parked

    SimSetup setup;
    setup.traffic = true;
    setup.vehicle_sizes["mod:units/car.e4p"] = {600.0f, 250.0f};
    Simulation sim(map, setup);
    REQUIRE(sim.spawners() == 1);
    const Vec3 parked = position_of(sim, ObjectId{7});
    std::size_t spawned = 0, removed = 0, most = 0;
    std::vector<ObjectId> seen;
    for (int i = 0; i < 20 * 120; ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            if (const auto* s = std::get_if<event::Spawned>(&e)) {
                ++spawned;
                seen.push_back(s->object);
                const Mover* m = sim.world().mover(s->object);
                REQUIRE(m != nullptr);
                CHECK(m->params.length == doctest::Approx(600));
                CHECK(distance_xy(position_of(sim, s->object), {0, 0, 0}) < 1);
            }
            removed += std::holds_alternative<event::Removed>(e);
        }
        most = std::max(most, sim.traffic_alive());
    }
    CHECK(spawned >= 3);
    CHECK(removed >= 2);
    CHECK(most <= 2);
    CHECK(seen.front() != ObjectId{7});
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.spawned.size() == sim.traffic_alive());
    for (const auto& t : snap.spawned) {
        CHECK(t.prototype == "Mod:Units/Car.e4p");
    }
    // Parked vehicles never drive off, and are never removed.
    CHECK(sim.world().mover(ObjectId{7})->actions.empty());
    CHECK(distance_xy(position_of(sim, ObjectId{7}), parked) < 1);

    setup.traffic = false;
    Simulation quiet(map, setup);
    for (int i = 0; i < 20 * 30; ++i) {
        quiet.tick();
    }
    CHECK(quiet.traffic_alive() == 0);
}

TEST_CASE("simulation: people flee from danger and go back to what they did") {
    Simulation sim(SimSetup{});
    sim.submit(cmd::Spawn{ObjectKind::Person, "", "p", {0, 0, 0}, 0, kNoPlayer});
    sim.tick();
    const ObjectId p = sim.world().find_by_name("p");
    sim.submit(cmd::Wait{p, 100});
    sim.submit(cmd::Flee{p, {-100, 0, 0}, 500});
    sim.tick();
    REQUIRE(sim.world().mover(p)->actions.size() == 2);
    CHECK(sim.world().mover(p)->actions.front().type == Action::Type::Flee);
    for (int i = 0; i < 20 * 10 && sim.world().mover(p)->actions.size() == 2; ++i) {
        sim.tick();
    }
    CHECK(distance_xy(position_of(sim, p), {-100, 0, 0}) > 500);
    REQUIRE(sim.world().mover(p)->actions.size() == 1);
    CHECK(sim.world().mover(p)->actions.front().type == Action::Type::Wait);
}

TEST_CASE("simulation: snapshots are sorted by id") {
    auto map = test::flat_map();
    for (std::uint32_t id : {40u, 3u, 17u, 8u}) {
        map.objects.push_back(placed(id % 2 ? model::MapObjectKind::Person : model::MapObjectKind::Vehicle, id,
                                     {static_cast<float>(id) * 10, 0, 0}));
    }
    map.objects.push_back(placed(model::MapObjectKind::Object, 2, {}));
    Simulation sim(map, {});
    sim.submit(cmd::Spawn{ObjectKind::Person, "", "new", {}, 0, kNoPlayer});
    sim.tick();
    Snapshot s;
    sim.write_snapshot(s);
    REQUIRE(s.objects.size() == 5); // the four movers and the spawned person
    for (std::size_t i = 1; i < s.objects.size(); ++i) {
        CHECK(s.objects[i - 1].id < s.objects[i].id);
    }
    CHECK(s.objects.back().id == ObjectId{41});
    REQUIRE(s.find(ObjectId{17}));
    CHECK(s.find(ObjectId{17})->position.x == doctest::Approx(170));
    CHECK_FALSE(s.find(ObjectId{2}));
    CHECK(s.tick == 1);
}

TEST_CASE("interpolation between two states of an object") {
    ObjectState a, b;
    a.position = {0, 0, 0};
    b.position = {10, 20, 0};
    a.flags = b.flags = kUpright;
    a.heading = 0;
    b.heading = 1;
    Vec3 pos;
    Mat3 rot;
    interpolate(a, b, 0.5f, pos, rot);
    CHECK(pos.x == doctest::Approx(5));
    CHECK(pos.y == doctest::Approx(10));
    CHECK(heading_of(rot) == doctest::Approx(0.5f));
}

TEST_CASE("simulation: objects keep lists of commands whose names ignore case") {
    auto map = test::cross_map();
    model::MapObject gate = placed(model::MapObjectKind::Object, 5, {0, 300, 0});
    gate.name = "ZugalarmW1";
    gate.commands = {"VCmdLZW1", "vcmdlzw1", "DummyIsOelspur"};
    map.objects.push_back(gate);
    Simulation sim(map, {});
    const ObjectId id{5};
    const World& w = sim.world();
    const std::uint32_t s = w.slot(id);
    REQUIRE(s != World::kNoSlot);
    REQUIRE(w.commands(s).size() == 2); // the map's duplicate in another case is dropped
    CHECK(w.find_command(s, "VCMDLZW1") != nullptr);
    CHECK(w.find_command(s, "dummyisoelspur") != nullptr);

    sim.execute(cmd::AssignCommand{id, "DummyHasWarningLights"});
    sim.execute(cmd::AssignCommand{id, "DUMMYHasWarningLights"}); // has it already
    CHECK(w.commands(sim.world().slot(id)).size() == 3);
    CHECK(w.find_command(s, "dummyhaswarninglights")->name == "DummyHasWarningLights");

    sim.execute(cmd::EnableCommand{id, "vcmdLZW1", false});
    CHECK_FALSE(w.find_command(s, "VCmdLZW1")->enabled);
    sim.execute(cmd::EnableCommand{id, "NoSuchCommand", true}); // nothing to enable
    CHECK(w.find_command(s, "NoSuchCommand") == nullptr);
    sim.execute(cmd::AssignCommand{id, "VCMDLZW1"}); // assigning again does not enable it
    CHECK_FALSE(w.find_command(s, "VCmdLZW1")->enabled);

    sim.execute(cmd::DisableAllCommands{id});
    for (const ObjectCommand& c : w.commands(s)) CHECK_FALSE(c.enabled);
    sim.execute(cmd::RemoveCommand{id, "dummyisoelspur"});
    CHECK(w.find_command(s, "DummyIsOelspur") == nullptr);
    CHECK(w.commands(s).size() == 2);

    // Players may not change an object's commands.
    sim.submit({PlayerId{1}, cmd::AssignCommand{id, "Cheat"}});
    sim.tick();
    CHECK(count_events<event::CommandRejected>(sim) == 1);
    CHECK(sim.world().find_command(sim.world().slot(id), "Cheat") == nullptr);
}

TEST_CASE("simulation: placements keep their own commands and spawns use prototype defaults") {
    auto map = test::cross_map();
    model::MapObject truck = placed(model::MapObjectKind::Vehicle, 7, {0, 300, 0});
    truck.prototype = "mod:Prototypes/Vehicles/TLF.e4p";
    truck.commands = {"VcmdSiren", "moveto"};
    map.objects.push_back(truck);
    truck.id = 8;
    truck.commands.clear();
    map.objects.push_back(truck);
    SimSetup setup;
    model::UnitPrototype tlf;
    tlf.commands = {"MoveTo", "EmptyCar", "Extinguish"};
    setup.units.emplace("mod:prototypes/vehicles/tlf.e4p", tlf);
    Simulation sim(map, setup);
    const World& w = sim.world();
    const auto names = [&](ObjectId id) {
        std::vector<std::string> out;
        for (const ObjectCommand& c : w.commands(w.slot(id))) out.push_back(c.name);
        return out;
    };
    CHECK(names(ObjectId{7}) == std::vector<std::string>{"VcmdSiren", "moveto"});
    CHECK(names(ObjectId{8}).empty());

    const ObjectId next = w.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "MOD:Prototypes/Vehicles/tlf.e4p", "tlf2", {500, 0, 0}, 0,
                           PlayerId{1}});
    REQUIRE(w.exists(next));
    CHECK(names(next) == std::vector<std::string>{"MoveTo", "EmptyCar", "Extinguish"});
}

TEST_CASE("simulation: game speed 0 pauses time, money and groups reach the snapshot") {
    SimSetup setup;
    setup.money = 75000;
    Simulation sim(setup);
    sim.submit(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0}, 0, kNoPlayer});
    sim.tick();
    const ObjectId car = sim.world().find_by_name("CAR");
    REQUIRE(car);

    sim.submit(cmd::SetGameSpeed{0});
    sim.submit(cmd::MoveTo{car, {600, 0, 0}});
    const std::uint64_t ticks = sim.tick_count();
    for (int i = 0; i < 20; ++i) {
        sim.tick();
    }
    CHECK(sim.tick_count() == ticks);
    CHECK(position_of(sim, car).x == doctest::Approx(0));
    CHECK(sim.game_speed() == 0);

    sim.submit(cmd::SetGameSpeed{1});
    for (int i = 0; i < 20; ++i) {
        sim.tick();
    }
    CHECK(position_of(sim, car).x > 0);

    sim.submit(cmd::AddMoney{-5000});
    sim.submit(cmd::SetGroup{2, {car, ObjectId{9999}, car}});
    sim.submit(CommandMessage{PlayerId{1}, cmd::SetMoney{1}}); // players may not set money
    sim.submit(cmd::SetGroup{kGroupCount + 1, {car}});
    sim.tick();
    CHECK(sim.money() == 70000);
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.money == 70000);
    CHECK(snap.game_speed == 1);
    REQUIRE(snap.groups[1].size() == 1);
    CHECK(snap.groups[1][0] == car);
    CHECK(snap.groups[0].empty());
}

TEST_CASE("simulation: time of day advances with ticks, wraps midnight, and is system-only") {
    SimSetup setup;
    setup.freeplay = true;
    Simulation sim(setup);
    CHECK(sim.is_freeplay());
    CHECK(sim.time_of_day() == doctest::Approx(0.0));

    // Players may not change time of day.
    sim.submit(CommandMessage{PlayerId{1}, cmd::SetTimeOfDay{3600.0f}});
    sim.tick();
    CHECK(sim.time_of_day() == doctest::Approx(sim.dt()));

    // System command sets time just before midnight; advancing wraps into the next day.
    sim.execute(cmd::SetTimeOfDay{86399.0f});
    CHECK(sim.time_of_day() == doctest::Approx(86399.0));
    for (int i = 0; i < 20; ++i) { // 20 ticks at 20 Hz = 1.0 s
        sim.tick();
    }
    CHECK(sim.time_of_day() == doctest::Approx(0.0).epsilon(1e-4));

    // Paused: time of day does not advance.
    sim.submit(cmd::SetGameSpeed{0});
    sim.tick();
    CHECK(sim.time_of_day() == doctest::Approx(0.0).epsilon(1e-4));
}

TEST_CASE("simulation: traffic toggle and snapshot kind counts") {
    SimSetup setup;
    setup.traffic = true;
    Simulation sim(setup);
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "v.e4p", "v", {0, 0, 0}, 0, PlayerId{1}});
    sim.execute(cmd::Spawn{ObjectKind::Person, "p.e4p", "p", {10, 0, 0}, 0, PlayerId{1}});
    sim.execute(cmd::Spawn{ObjectKind::House, "h.e4p", "h", {20, 0, 0}, 0, PlayerId{0}});

    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.traffic_enabled == true);
    CHECK(snap.kind_counts[static_cast<std::size_t>(ObjectKind::Vehicle)] == 1);
    CHECK(snap.kind_counts[static_cast<std::size_t>(ObjectKind::Person)] == 1);
    CHECK(snap.kind_counts[static_cast<std::size_t>(ObjectKind::House)] == 1);
    CHECK(snap.kind_counts[static_cast<std::size_t>(ObjectKind::Object)] == 0);
    CHECK(snap.kind_counts[static_cast<std::size_t>(ObjectKind::OpenHouse)] == 0);

    // Players may not toggle traffic.
    sim.submit(CommandMessage{PlayerId{1}, cmd::SetTrafficEnabled{false}});
    sim.tick();
    sim.write_snapshot(snap);
    CHECK(snap.traffic_enabled == true);

    sim.submit(cmd::SetTrafficEnabled{false});
    sim.tick();
    sim.write_snapshot(snap);
    CHECK(snap.traffic_enabled == false);
}

TEST_CASE("simulation: an object a script creates is drawn where it is put") {
    Simulation sim(SimSetup{});
    const ObjectId tag = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "sichtung_rot.e4p", "tag", {100, 200, 0}, 0, kNoPlayer});
    sim.tick();
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(tag)); // drawn before it is ever moved
    CHECK(snap.find(tag)->position.x == doctest::Approx(100));
    sim.execute(cmd::SetPosition{tag, {100, 200, 300}}); // hung above a patient, as BFERF's Sichtung does
    sim.tick();
    sim.write_snapshot(snap);
    const auto listed = std::find_if(snap.spawned.begin(), snap.spawned.end(),
                                     [&](const Snapshot::Spawned& s) { return s.id == tag; });
    REQUIRE(listed != snap.spawned.end());
    CHECK(listed->prototype == "sichtung_rot.e4p");
    CHECK_FALSE(listed->vehicle);
    const ObjectState* state = snap.find(tag);
    REQUIRE(state);
    CHECK(state->position.z == doctest::Approx(300));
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

TEST_CASE("simulation: people go round parked vehicles without jittering") {
    // Two trucks side by side with a gap, and walkers crossing from all round, players' and not.
    for (const PlayerId owner : {PlayerId{kNoPlayer}, PlayerId{1}}) {
        int bad = 0;
        std::string report;
        for (int angle = 0; angle < 360; angle += 5) {
            Simulation sim(SimSetup{});
            sim.submit(cmd::Spawn{ObjectKind::Vehicle, "truck.e4p", "truck", {0, 0, 0}, 0.3f, kNoPlayer});
            sim.submit(cmd::Spawn{ObjectKind::Vehicle, "truck.e4p", "other", {0, 260, 0}, 0.3f, kNoPlayer});
            const float a = static_cast<float>(angle) * 3.14159265f / 180.0f;
            const Vec3 from{700 * std::cos(a), 700 * std::sin(a), 0}, to{-from.x, -from.y + 130, 0};
            sim.submit(cmd::Spawn{ObjectKind::Person, "man.e4p", "man", from, 0, owner});
            sim.tick();
            const ObjectId man = sim.world().find_by_name("MAN");
            REQUIRE(man);
            sim.submit(cmd::MoveTo{man, to});
            Vec3 last = position_of(sim, man), step{};
            int turns_back = 0, ticks = 0;
            bool arrived = false;
            for (; ticks < 1200 && !arrived; ++ticks) {
                sim.tick();
                const Vec3 p = position_of(sim, man), d = p - last;
                if (d.x * step.x + d.y * step.y < -0.5f) {
                    ++turns_back;
                }
                if (std::abs(d.x) + std::abs(d.y) > 0.1f) {
                    step = d;
                }
                last = p;
                arrived = sim.world().mover(man)->actions.empty();
            }
            if (!arrived || turns_back > 2 || distance_xy(last, to) > 100) {
                ++bad;
                report += std::to_string(angle) + "(turns " + std::to_string(turns_back) + " ticks " +
                          std::to_string(ticks) + " left " + std::to_string(static_cast<int>(distance_xy(last, to))) +
                          ") ";
            }
        }
        INFO("player " << (owner != PlayerId{kNoPlayer}) << ": " << report);
        CHECK(bad == 0);
    }
}

TEST_CASE("simulation: traffic spawns see removals and earlier spawns in the same tick") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{0, 0, 0}, {1800, 0, 0}};
    map.entities.push_back(path);
    model::MapEntity spawn;
    spawn.name = "cars";
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.reference = path.name;
    spawn.spawn.active = false;
    spawn.spawn.kind = 1;
    spawn.spawns = {{"car", 1}};
    map.entities.push_back(spawn);
    map.entities.push_back(spawn);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 1, {1000, 0, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 2, {100, 0, 0}));
    SimSetup setup;
    setup.traffic = true;
    Simulation sim(map, setup);
    REQUIRE(sim.spawners() == 0);
    sim.execute(cmd::SetSpawnPointEnabled{"cars", true});
    REQUIRE(sim.spawners() == 2);
    sim.execute(cmd::DeleteOwner{ObjectId{1}});
    sim.tick();
    CHECK_FALSE(sim.world().exists(ObjectId{1}));
    CHECK(sim.traffic_alive() == 0); // car 2 still blocks both spawners after the erase
    sim.execute(cmd::Remove{ObjectId{2}});
    for (int i = 0; i < 25 && sim.traffic_alive() == 0; ++i) {
        sim.tick();
    }
    CHECK(sim.traffic_alive() == 1); // only one vehicle fits here
}

TEST_CASE("simulation: path deletion waits until every mover has taken its turn") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "exit";
    path.kind = model::MapEntityKind::Path;
    path.points = {{0, 0, 0}, {150, 0, 0}};
    path.path_mode = 0;
    map.entities.push_back(path);
    map.objects.push_back(placed(model::MapObjectKind::Person, 1, {}));
    map.objects.push_back(placed(model::MapObjectKind::Person, 2, {0, 1000, 0}));
    Simulation sim(map, {});
    sim.execute(cmd::SetPathOnFinishDeleteObject{0, true});
    sim.execute(cmd::FollowPath{ObjectId{1}, "exit"});
    sim.execute(cmd::Wait{ObjectId{2}, 60});
    float previous = 60;
    for (int i = 0; i < 200 && sim.world().exists(ObjectId{1}); ++i) {
        sim.tick();
        const auto* other = sim.world().mover(ObjectId{2});
        REQUIRE(other);
        REQUIRE_FALSE(other->actions.empty());
        CHECK(other->actions.front().value < previous);
        previous = other->actions.front().value;
    }
    CHECK_FALSE(sim.world().exists(ObjectId{1}));
    CHECK(count_events<event::Removed>(sim) == 1);
}

TEST_CASE("simulation: buildings without bounds still load and leave the ground clear") {
    auto map = test::flat_map();
    auto house = placed(model::MapObjectKind::House, 1, {});
    house.bounds = {};
    map.objects.push_back(house);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 2, {1000, 0, 0}));
    Simulation sim(map, {});
    CHECK(sim.world().exists(ObjectId{1}));
    CHECK(sim.place_free(ObjectId{2}, {}, 0));
}

TEST_CASE("simulation: action insertion at queue boundaries and on repeated requests") {
    Simulation sim(SimSetup{});
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "p", {}, 0, kNoPlayer});
    const auto queue = [&] {
        std::string result;
        for (const auto& a : sim.world().mover(id)->actions) result += static_cast<char>(a.value);
        return result;
    };
    const auto wait = [&](char name, ActionInsert mode = ActionInsert::Append) {
        sim.execute(cmd::Wait{id, static_cast<float>(name), mode});
    };
    struct Case {
        ActionInsert mode;
        const char* empty;
        const char* one;
        const char* repeated;
    };
    const Case cases[] = {
        {ActionInsert::Append, "X", "AX", "ABCXY"},
        {ActionInsert::Insert, "X", "XA", "YXABC"},
        {ActionInsert::InsertAfterFirst, "X", "AX", "AYXBC"},
        {ActionInsert::InsertBeforeLast, "", "XA", "ABXYC"},
        {ActionInsert::NewList, "X", "X", "Y"},
        {ActionInsert::ReplaceFirst, "X", "X", "YBC"}, // safe fallback on empty
        {static_cast<ActionInsert>(6), "", "A", "ABC"},
    };
    for (const Case& c : cases) {
        sim.execute(cmd::ClearActions{id});
        wait('X', c.mode);
        CHECK(queue() == c.empty);
        wait('A', ActionInsert::NewList);
        wait('X', c.mode);
        CHECK(queue() == c.one);
        wait('A', ActionInsert::NewList);
        wait('B');
        wait('C');
        wait('X', c.mode);
        wait('Y', c.mode);
        CHECK(queue() == c.repeated);
    }
}

TEST_CASE("simulation: protected vehicle exit refuses replacement but accepts inserts and explicit clear") {
    Simulation sim(SimSetup{});
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "p", {}, 0, kNoPlayer});
    sim.execute(cmd::LeaveVehicle{id});
    sim.execute(cmd::Wait{id, 1});
    sim.execute(cmd::MoveTo{id, {100, 0, 0}, ActionInsert::NewList});
    sim.execute(cmd::Wait{id, 2, ActionInsert::ReplaceFirst});
    sim.execute(cmd::Wait{id, 3, ActionInsert::InsertAfterFirst});
    const auto& q = sim.world().mover(id)->actions;
    REQUIRE(q.size() == 3);
    CHECK(q.front().type == Action::Type::LeaveVehicle);
    CHECK(q[1].value == 3);
    CHECK(q[2].value == 1);
    sim.execute(cmd::ClearActions{id});
    CHECK(q.empty());
}

TEST_CASE("simulation: a queued command defers clearing its own list to the last new list boundary") {
    Simulation sim(SimSetup{});
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "p", {}, 0, kNoPlayer});
    const auto queue = [&] {
        std::vector<float> result;
        for (const auto& a : sim.world().mover(id)->actions) result.push_back(a.value);
        return result;
    };
    const auto run = [&](ActionInsert insert) {
        cmd::ExecuteCommand queued;
        queued.object = id;
        queued.command = "test";
        sim.execute(queued);
        sim.execute(cmd::Wait{id, 1});
        sim.execute(cmd::Wait{id, 2});
        sim.set_command_handler([&, insert](const Simulation::ScriptCommandCall&) {
            sim.execute(cmd::Wait{id, 3, ActionInsert::NewList});
            sim.execute(cmd::Wait{id, 4});
            CHECK(queue() == std::vector<float>{0, 1, 2, 3, 4});
            sim.execute(cmd::Wait{id, 5, insert});
        });
        sim.tick();
        return queue();
    };
    CHECK(run(ActionInsert::Append) == std::vector<float>{3, 4, 5});
    CHECK(run(ActionInsert::Insert) == std::vector<float>{3, 4});
    CHECK(run(ActionInsert::InsertAfterFirst) == std::vector<float>{3, 4});
    CHECK(run(ActionInsert::InsertBeforeLast) == std::vector<float>{3, 5, 4});
    CHECK(run(ActionInsert::NewList) == std::vector<float>{5});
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

TEST_CASE("simulation: scripted rotation completes between adjacent station bays") {
    Simulation sim(SimSetup{});
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "", {180, 0, 0}, -1.5707963f, kNoPlayer});
    sim.execute(cmd::RotateTarget{car, car, {0, 0, -1.5707963f}, 0.1f, ActionInsert::NewList});
    sim.tick();
    CHECK(sim.world().mover(car)->heading == doctest::Approx(-0.7853982f));
    sim.tick();
    CHECK(sim.world().mover(car)->heading == doctest::Approx(-1.5707963f));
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

TEST_CASE("simulation: a script command that replaces its own protected list appends instead") {
    Simulation sim(SimSetup{});
    const ObjectId engine = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "engine", {}, 0, kNoPlayer});
    const ObjectId person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "p", {}, 0, kNoPlayer});
    // BFERF's quick attack: a new list with "leave the engine", then another with the walk.
    sim.set_command_handler([&](const Simulation::ScriptCommandCall&) {
        sim.execute(cmd::LeaveVehicle{person, ActionInsert::NewList});
        sim.execute(cmd::MoveTo{person, {500, 0, 0}, ActionInsert::NewList});
    });
    cmd::ExecuteCommand queued;
    queued.object = engine;
    queued.command = "Schnellangriff";
    sim.execute(queued);
    sim.tick();
    const auto& q = sim.world().mover(person)->actions;
    REQUIRE(q.size() == 2);
    CHECK(q[0].type == Action::Type::LeaveVehicle);
    CHECK(q[1].type == Action::Type::Move);
    // Outside that command the protected front still refuses a new list.
    sim.execute(cmd::MoveTo{person, {0, 500, 0}, ActionInsert::NewList});
    CHECK(q.size() == 2);
}

TEST_CASE("traffic control: special lights, a closure or an officer turn traffic onto the return lane") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1850, 0, 0}, {-1200, 0, 0}, {1800, 0, 0}};
    path.widths = {150, 150};
    map.entities.push_back(path);
    const ObjectId driver{1}, sign{2};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 1, {-1800, -150, 0}));
    bool officer = false, legacy = false, individual = false, sideways = false;
    bool veto = false;
    SUBCASE("script redirects one car on the path") { individual = true; }
    SUBCASE("special lights") { legacy = true; }
    SUBCASE("native closure") {}
    SUBCASE("police redirect") { officer = true; }
    SUBCASE("police redirect facing sideways") { officer = sideways = true; }
    SUBCASE("the mission refuses a police redirect") { officer = veto = true; }
    map.objects.push_back(placed(officer ? model::MapObjectKind::Person : model::MapObjectKind::Vehicle,
                                 2, {300, -150, 0}, officer ? (sideways ? kPi * 0.5f : kPi) : 0));
    Simulation sim(map, {});
    if (veto) {
        sim.set_mission_handler([&](const MissionCall& call) {
            if (call.kind != MissionCall::Kind::RedirectVehicle) return 0;
            CHECK(call.object == sign);
            CHECK(call.other == driver);
            return 1;
        });
        sim.execute(cmd::SetMissionActive{true});
    }
    if (officer) {
        cmd::PushOrder redirect;
        redirect.object = sign;
        redirect.kind = OrderKind::Redirect;
        sim.execute(redirect);
    } else if (individual) {
        sim.execute(cmd::FollowPath{driver, "road"});
        for (int i = 0; i < 80; ++i) sim.tick();
        cmd::PushOrder redirect;
        redirect.object = driver;
        redirect.kind = OrderKind::RedirectCar;
        redirect.insert = ActionInsert::NewList;
        sim.execute(redirect);
    } else if (legacy) {
        sim.execute(cmd::SetLight{sign, LightKind::Special, 1});
    } else {
        sim.execute(cmd::SetLightGroup{sign, "ta_closed", true});
    }
    if (!individual) sim.execute(cmd::FollowPath{driver, "road"});
    bool reached = false, turned = false;
    for (int tick = 0; tick < 500; ++tick) {
        const auto before = position_of(sim, driver);
        sim.tick();
        const auto p = position_of(sim, driver);
        REQUIRE(distance_xy(before, p) < 40);
        if (veto) {
            if (sim.mission_calls_made(MissionCall::Kind::RedirectVehicle) > 0) {
                for (int i = 0; i < 5; ++i) sim.tick();
                CHECK(sim.mission_calls_made(MissionCall::Kind::RedirectVehicle) == 1);
                CHECK_FALSE(sim.world().mover(driver)->redirect_source);
                CHECK_FALSE(sim.world().mover(driver)->stopped_by_roadblock);
                return;
            }
            continue;
        }
        REQUIRE(p.x < 100);
        reached |= p.x > -500;
        turned |= reached && p.x < -1000 && p.y > 110;
        if (sim.world().mover(driver)->actions.empty()) break;
    }
    CHECK_FALSE(veto);
    CHECK(turned);
    CHECK(sim.world().mover(driver)->path_direction == -1);
    CHECK(distance_xy(position_of(sim, driver), {-1850, 150, 0}) < 50);
}

TEST_CASE("traffic control: a late closure gives the lead car room in a packed queue around a bend") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-720, 1850, 0}, {-720, 600, 0}};
    for (int i = 3; i >= 0; --i) {
        const float angle = static_cast<float>(i) * kPi / 8;
        path.points.push_back({-120 - 600 * std::sin(angle), 600 - 600 * std::cos(angle), 0});
    }
    // The lead car must reverse past two path points before turning.
    path.points.insert(path.points.end(), {{600, 0, 0}, {660, 0, 0}, {1850, 0, 0}});
    path.widths.resize(path.points.size() - 1, 150);
    map.entities.push_back(path);
    SimSetup setup;
    setup.vehicle_sizes["car"] = {240, 110};
    setup.vehicle_sizes["van"] = {280, 120};
    const ObjectId sign{8};
    for (std::uint32_t i = 1; i <= 7; ++i) {
        const float angle = i <= 4 ? 0.f : static_cast<float>(i - 4) * 0.37f;
        const Vec3 at = i < 4 ? Vec3{700 - 280 * static_cast<float>(i - 1), -150, 0}
                              : Vec3{-120 - 750 * std::sin(angle), 600 - 750 * std::cos(angle), 0};
        auto car = placed(model::MapObjectKind::Vehicle, i, at, -angle);
        car.prototype = i == 2 ? "van" : "car";
        map.objects.push_back(car);
    }
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, sign.value, {960, -90, 0}));
    Simulation sim(map, setup);
    for (std::uint32_t i = 1; i <= 7; ++i) sim.execute(cmd::FollowPath{ObjectId{i}, "road"});
    for (int i = 0; i < 20; ++i) sim.tick();
    sim.execute(cmd::SetLight{sign, LightKind::Special, 1});
    const float tail_y = position_of(sim, ObjectId{7}).y;
    bool tail_backed_up = false;
    bool checked_exit = false;
    std::vector<Obstacle> cars;
    for (int tick = 0; tick < 1100; ++tick) {
        sim.tick();
        if (tick < 40) tail_backed_up |= position_of(sim, ObjectId{7}).y > tail_y + 50;
        const Mover* lead = sim.world().mover(ObjectId{1});
        REQUIRE(lead);
        if (!checked_exit && lead->path_direction < 0 && !lead->redirect_source) {
            REQUIRE(lead->next < lead->route.size());
            CHECK(lead->route[lead->next].position.x < position_of(sim, lead->id).x);
            checked_exit = true;
        }
        cars.clear();
        for (const Mover& m : sim.world().movers()) {
            const Vec3 p = position_of(sim, m.id);
            const Obstacle box{p.x, p.y, m.params.length / 2, m.params.width / 2, m.heading, 0, 150, m.id};
            for (const auto& other : cars) REQUIRE(overlap_depth(box, other) <= 0);
            cars.push_back(box);
        }
        REQUIRE(cars.size() == 8);
    }
    CHECK(tail_backed_up);
    CHECK(checked_exit);
    for (std::uint32_t i = 1; i <= 7; ++i) {
        CHECK(sim.world().mover(ObjectId{i})->path_direction == -1);
        CHECK(position_of(sim, ObjectId{i}).y > 100);
    }
}

TEST_CASE("traffic control: a boxed queue waits for room and releases on cancellation") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1850, 0, 0}, {1850, 0, 0}};
    path.widths = {150};
    map.entities.push_back(path);
    const ObjectId lead{3}, follower{2}, parked{1}, sign{4};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, parked.value, {-520, -150, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, follower.value, {-260, -150, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, lead.value, {0, -150, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, sign.value, {260, -90, 0}));
    Simulation sim(map, {});
    for (auto id : {lead, follower}) sim.execute(cmd::FollowPath{id, "road"});
    for (int i = 0; i < 20; ++i) sim.tick();
    sim.execute(cmd::SetLightGroup{sign, "ta_closed", true});
    for (int tick = 0; tick < 200; ++tick) {
        sim.tick();
        REQUIRE(position_of(sim, parked).x == -520);
        REQUIRE(position_of(sim, follower).x >= -280);
        REQUIRE(position_of(sim, lead).x == 0);
    }
    sim.execute(cmd::Remove{parked});
    for (int i = 0; i < 10; ++i) sim.tick();
    REQUIRE(position_of(sim, follower).x < -300);
    SUBCASE("cancel the closure while the follower is reversing") {
        sim.execute(cmd::SetLightGroup{sign, "ta_closed", false});
        sim.execute(cmd::Remove{sign});
        for (int i = 0; i < 140; ++i) sim.tick();
        CHECK(position_of(sim, follower).x > 500);
        CHECK(sim.world().mover(follower)->path_direction == 1);
    }
    SUBCASE("keep the closure in place") {
        for (int i = 0; i < 350; ++i) sim.tick();
        CHECK(position_of(sim, lead).x < -500);
        CHECK(position_of(sim, lead).y > 100);
        CHECK(position_of(sim, follower).y > 100);
    }
}

TEST_CASE("traffic control: arrows pass the sign on the indicated side then rejoin the path") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1850, 0, 0}, {-150, 0, 0}, {300, 0, 0}, {1850, 0, 0}};
    map.entities.push_back(path);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 1, {-1850, 0, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 2, {}));
    const ObjectId driver{1}, sign{2};
    std::string group = "ta_left";
    SUBCASE("left") {}
    SUBCASE("light switched on at the back bumper") { map.objects.front().position.x = -310; }
    SUBCASE("right") { group = "ta_right"; }
    SUBCASE("center out with a blocked left side") {
        group = "ta_center";
        map.objects.push_back(placed(model::MapObjectKind::Vehicle, 3, {0, 180, 0}));
    }
    Simulation sim(map, {});
    sim.execute(cmd::SetLightGroup{sign, "ta_closed", true});
    sim.execute(cmd::SetLightGroup{sign, group, true});
    REQUIRE(sim.world().lights(sign).groups_on.size() == 1);
    sim.execute(cmd::FollowPath{driver, "road"});
    bool passed = false;
    for (int tick = 0; tick < 500; ++tick) {
        sim.tick();
        const auto p = position_of(sim, driver);
        if (std::abs(p.x) < 180) {
            REQUIRE((group == "ta_left" ? p.y : -p.y) > 110);
            passed = true;
        }
        if (sim.world().mover(driver)->actions.empty()) break;
    }
    CHECK(passed);
    CHECK(distance_xy(position_of(sim, driver), {1850, 0, 0}) < 50);
}

TEST_CASE("traffic control: an offscreen queue at a roadblock survives timeouts and retires when released") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1800, 0, 0}, {1400, 0, 0}};
    map.entities.push_back(path);
    model::MapEntity spawn;
    spawn.name = "cars";
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.reference = path.name;
    spawn.spawn.kind = 1;
    spawn.spawn.interval = 1;
    spawn.spawn.limit = 2;
    spawn.spawns = {{"car", 1}};
    map.entities.push_back(spawn);
    map.objects.push_back(placed(model::MapObjectKind::Person, 1, {1200, -100, 0}, kPi));
    SimSetup setup;
    setup.traffic = true;
    Simulation sim(map, setup);
    cmd::PushOrder halt;
    halt.object = ObjectId{1};
    halt.kind = OrderKind::Halt;
    halt.halt_type = 1; // vehicles
    halt.value = 500;
    sim.execute(halt);
    sim.submit({PlayerId{1}, cmd::ReportCamera{{50000, 0, 400}, {0, 0, -1}}});
    ObjectId first{};
    for (int i = 0; i < 20 * 60; ++i) {
        sim.tick();
        for (const Mover& m : sim.world().movers()) {
            if (!m.traffic) continue;
            if (!first) first = m.id;
            REQUIRE(position_of(sim, m.id).x <= 1160);
        }
        REQUIRE(count_events<event::Removed>(sim) == 0);
    }
    REQUIRE(sim.traffic_alive() == 2);
    REQUIRE(sim.world().mover(first));
    CHECK(sim.world().mover(first)->lod == LodTier::Coarse);
    CHECK(position_of(sim, first).x > 500);
    SUBCASE("clear the roadblock") {
        sim.execute(cmd::ClearActions{ObjectId{1}});
        for (int i = 0; i < 200 && sim.world().exists(first); ++i) sim.tick();
        CHECK_FALSE(sim.world().exists(first));
        CHECK(sim.stats().traffic_arrived == 1);
    }
    SUBCASE("turn both waiting cars back towards the spawn end") {
        sim.execute(cmd::SetSpawnPointEnabled{"cars", false});
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "barrier", {1400, 0, 0}, 0, kNoPlayer});
        const ObjectId barrier = sim.world().find_by_name("barrier");
        REQUIRE(barrier);
        sim.execute(cmd::SetLight{barrier, LightKind::Special, 1});
        sim.execute(cmd::ClearActions{ObjectId{1}});
        bool returning = false;
        std::uint32_t arrivals = 0;
        for (int i = 0; i < 600 && sim.traffic_alive(); ++i) {
            sim.tick();
            arrivals += sim.stats().traffic_arrived;
            if (sim.world().exists(first)) returning |= position_of(sim, first).x < -1000;
        }
        CHECK(returning);
        CHECK(sim.traffic_alive() == 0);
        CHECK(arrivals == 2);
    }
    SUBCASE("cancel the path") {
        sim.execute(cmd::ClearActions{first});
        sim.tick();
        CHECK(sim.world().exists(first));
    }
}

TEST_CASE("traffic: stuck NPC vehicles are removed unless held by a roadblock") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1800, 0, 0}, {-1800, 2500, 0}};
    map.entities.push_back(path);
    model::MapEntity spawn;
    spawn.name = "cars";
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.reference = path.name;
    spawn.spawn.kind = 1;
    spawn.spawn.interval = 1;
    spawn.spawn.limit = 1;
    spawn.spawns = {{"car", 1}};
    map.entities.push_back(spawn);
    bool expect_removed = true;
    bool roadblock = false;
    SUBCASE("water across the path") {
        test::set_area(map, 0, 160, 255, 175, 253);
    }
    SUBCASE("a parked vehicle across the path") {
        map.objects.push_back(placed(model::MapObjectKind::Vehicle, 1, {-1800, 1800, 0}, 0));
    }
    SUBCASE("a police roadblock across the path") {
        expect_removed = false;
        roadblock = true;
        map.objects.push_back(placed(model::MapObjectKind::Person, 1, {-1800, 1800, 0}, -kPi / 2));
    }
    SimSetup setup;
    setup.traffic = true;
    Simulation sim(map, setup);
    if (roadblock) {
        cmd::PushOrder halt;
        halt.object = ObjectId{1};
        halt.kind = OrderKind::Halt;
        halt.halt_type = 1; // vehicles
        halt.value = 500;
        sim.execute(halt);
    }
    std::size_t removed = 0;
    std::uint32_t stuck_count = 0;
    for (int i = 0; i < 20 * 90; ++i) {
        sim.tick();
        removed += count_events<event::Removed>(sim);
        stuck_count += sim.stats().traffic_stuck;
    }
    CHECK((removed > 0) == expect_removed);
    CHECK((stuck_count > 0) == expect_removed);
}

TEST_CASE("traffic: a stuck placed unnamed NPC vehicle is removed while a named one stays") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1800, 0, 0}, {-1800, 2500, 0}};
    map.entities.push_back(path);
    auto npc = placed(model::MapObjectKind::Vehicle, 1, {-1800, 0, 0}, kPi / 2);
    bool named = false;
    SUBCASE("unnamed") {}
    SUBCASE("named") {
        named = true;
        npc.name = "mission_car";
    }
    map.objects.push_back(npc);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 2, {-1800, 1200, 0}, 0));
    Simulation sim(map, {});
    const auto passenger = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "passenger", {-1800, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::AddPassenger{ObjectId{1}, passenger});
    REQUIRE(sim.world().mover(passenger)->vehicle == ObjectId{1});
    sim.execute(cmd::FollowPath{ObjectId{1}, "road"});
    std::size_t removed = 0;
    for (int i = 0; i < 20 * 90; ++i) {
        sim.tick();
        removed += count_events<event::Removed>(sim);
        if (i == 20 * 40) CHECK(removed == 0);
    }
    CHECK(removed == (named ? 0u : 2u)); // the car and who was in it
    CHECK(sim.world().exists(ObjectId{1}) == named);
    CHECK(sim.world().exists(passenger) == named);
}

TEST_CASE("traffic: a named map car on a spawn route is not traffic and stays at the path end") {
    auto map = test::flat_map();
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "through";
    path.points = {{-1900, 0, 0}, {2000, 0, 0}};
    auto& source = map.entities.emplace_back();
    source.kind = model::MapEntityKind::SpawnPoint;
    source.reference = "through";
    source.spawn.kind = 1;
    source.spawns = {{"car", 1}};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 1, {-1100, 0, 0}));
    map.objects.back().path = "through";
    map.objects.back().name = "mission_car";
    Simulation sim(map, {});
    CHECK((sim.world().flags(sim.world().slot(ObjectId{1})) & kTraffic) == 0);
    REQUIRE(run_until_idle(sim, ObjectId{1}, 40));
    for (int i = 0; i < 20; ++i) sim.tick();
    CHECK(sim.world().exists(ObjectId{1}));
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

TEST_CASE("simulation: a released witness finishes talking before resuming the civilian route") {
    Simulation sim(SimSetup{});
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "witness", {}, 0, kNoPlayer});
    bool release = true;
    SUBCASE("interview") {}
    SUBCASE("an ordinary animation replacement still cancels the command") { release = false; }
    if (release) {
        sim.execute(cmd::SetPersonBehaviour{
            id, cmd::BehaviourSetting::Behaviour, kBehaviourCivilianHostage, false, {}});
    }
    int resumes = 0;
    sim.set_command_handler([&](const Simulation::ScriptCommandCall& call) {
        if (call.command == "resume") {
            ++resumes;
            sim.execute(cmd::MoveTo{id, {500, 0, 0}});
            return;
        }
        sim.execute(cmd::SetPersonBehaviour{id, cmd::BehaviourSetting::Behaviour, 0, false, {}});
        sim.execute(cmd::ExecuteCommand{id, "resume", id, {}, {}, false, 0, false});
        sim.execute(cmd::SwitchAnim{id, "talk", ActionInsert::NewList});
        sim.execute(cmd::Wait{id, 2});
        sim.execute(cmd::SwitchAnim{id, "idle"});
        sim.execute(cmd::SwitchAnim{id, "idle", ActionInsert::Insert});
    });
    sim.execute(cmd::ExecuteCommand{id, "question", id, {}, {}, false, 0, false});
    for (int i = 0; i < 40; ++i) sim.tick();
    CHECK(resumes == 0);
    REQUIRE(run_until_idle(sim, id, 10));
    CHECK(resumes == (release ? 1 : 0));
    CHECK((position_of(sim, id).x > 400) == release);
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

TEST_CASE("traffic: a map car on a spawn route waits once for a scripted stop and retires at the exit") {
    auto map = test::flat_map();
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "through";
    path.points = {{-1900, 0, 0}, {2000, 0, 0}};
    auto& source = map.entities.emplace_back();
    source.kind = model::MapEntityKind::SpawnPoint;
    source.reference = "through";
    source.spawn.kind = 1;
    source.spawns = {{"car", 1}};
    auto& gate = map.entities.emplace_back();
    gate.kind = model::MapEntityKind::VirtualObject;
    gate.reference = "closed";
    gate.area.emplace().points = {{0, -200, 0}, {128, -200, 0}, {128, 200, 0}, {0, 200, 0}};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 1, {-1100, 0, 0}));
    map.objects.back().path = "through";
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 2, {-1100, 600, 0}));
    model::TerrainTypes types;
    auto& closed = types.types.emplace_back();
    closed.name = "closed";
    closed.speed[static_cast<std::size_t>(MoverClass::Car)] = 1;
    types.types.emplace_back().name = "open";
    types.types.back().speed.fill(1);
    SimSetup setup;
    setup.terrain_types = &types;
    Simulation sim(map, setup);
    const ObjectId car{1};
    int calls = 0;
    bool ignore = false;
    SUBCASE("the script reopens the lane") {}
    SUBCASE("the script allows this car through") { ignore = true; }
    sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind != MissionCall::Kind::CheckMoveCollision) return 0;
        CHECK(call.object == car);
        CHECK(call.params[0] == 1);
        ++calls;
        return ignore ? 1 : 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    CHECK(snapshot.spawned.empty());
    for (int i = 0; i < 140; ++i) sim.tick();
    REQUIRE(calls == 1);
    if (!ignore) {
        REQUIRE(sim.world().exists(car));
        CHECK(position_of(sim, car).x < 0);
        sim.execute(cmd::SetAreaTerrain{0, "open"});
    }
    for (int i = 0; i < 200 && sim.world().exists(car); ++i) sim.tick();
    CHECK_FALSE(sim.world().exists(car));
    CHECK(sim.world().exists(ObjectId{2}));
    CHECK(calls == 1);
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

TEST_CASE("traffic: a mutual deadlock clears one civilian and lets the other finish") {
    auto map = test::flat_map();
    for (int i = 0; i < 2; ++i) {
        const float side = i == 0 ? 1.f : -1.f;
        auto& path = map.entities.emplace_back();
        path.kind = model::MapEntityKind::Path;
        path.name = std::to_string(i);
        path.points = {{-1800 * side, 0, 0}, {1800 * side, 0, 0}};
        auto& source = map.entities.emplace_back();
        source.kind = model::MapEntityKind::SpawnPoint;
        source.reference = std::to_string(i);
        source.spawn.kind = 1;
        source.spawns = {{"car", 1}};
        auto& car = map.objects.emplace_back(placed(model::MapObjectKind::Vehicle,
                                                    static_cast<std::uint32_t>(i + 1),
                                                    {-135 * side, 0, 0}, i == 0 ? 0.f : 3.141593f));
        car.path = std::to_string(i);
    }
    Simulation sim(map, {});
    std::uint32_t stuck = 0, arrived = 0;
    for (int i = 0; i < 500; ++i) {
        sim.tick();
        if (i == 100) CHECK(sim.traffic_alive() == 2);
        stuck += sim.stats().traffic_stuck;
        arrived += sim.stats().traffic_arrived;
    }
    CHECK(stuck == 1);
    CHECK(arrived == 1);
}

TEST_CASE("simulation: a vehicle straddling the playable edge can pull back onto a road") {
    auto map = test::flat_map();
    test::set_area(map, 224, 0, 256, 256, 255); // playable up to x = 1536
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

TEST_CASE("simulation: a cutscene runs a car and a pedestrian along assigned paths") {
    auto map = test::flat_map();
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "approach";
    path.points = {{0, 0, 10}, {100, 0, 20}, {200, 0, 30}};
    Simulation sim(map, {});
    sim.set_mission_handler([](const MissionCall&) { return 0; });
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::SetMissionCutscene{true});
    for (const auto kind : {ObjectKind::Vehicle, ObjectKind::Person}) {
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{kind, "", "actor", {-900, 0, 0}, 0, kNoPlayer});
        sim.execute(cmd::SetObjectPath{id, "approach", {100, cmd::PathDirection::Forward}});
        for (int i = 0; i < 20; ++i) sim.tick();
        CHECK(position_of(sim, id).x == doctest::Approx(100));
        REQUIRE(run_until_idle(sim, id, 3));
        CHECK(position_of(sim, id).x == doctest::Approx(200));
    }
    CHECK(sim.mission_calls_made(MissionCall::Kind::PathFinished) == 2);
}

TEST_CASE("simulation: a flood retains the active dive sites within it") {
    auto map = test::flat_map();
    for (float r : {250.0f, 900.0f}) {
        auto& area = map.entities.emplace_back();
        area.kind = model::MapEntityKind::VirtualObject;
        area.reference = "Open";
        area.area.emplace().points = {{-r, -r, 0}, {r, -r, 0}, {r, r, 0}, {-r, r, 0}};
    }
    model::TerrainTypes types;
    auto& open = types.types.emplace_back();
    open.name = "Open";
    open.speed.fill(1);
    auto& dive = types.types.emplace_back();
    dive.name = "Diver";
    dive.speed[static_cast<std::size_t>(MoverClass::Diver)] = 1;
    types.types.emplace_back().name = "Deep Water";
    SimSetup setup;
    setup.terrain_types = &types;
    Simulation sim(map, setup);
    sim.execute(cmd::SetAreaTerrain{0, "Diver"});
    sim.execute(cmd::SetAreaTerrain{1, "Deep Water"});
    CHECK(sim.is_submergible({0, 0, 0}));
    CHECK_FALSE(sim.is_submergible({500, 0, 0}));
    sim.execute(cmd::SetAreaTerrain{0, "Deep Water"});
    CHECK_FALSE(sim.is_submergible({0, 0, 0}));

    map.entities[0].reference = "Diver";
    map.entities[1].reference = "Deep Water";
    Simulation placed(map, setup);
    CHECK(placed.exists_dive_area());
    CHECK(placed.is_submergible({0, 0, 0}));
    CHECK_FALSE(placed.is_submergible({500, 0, 0}));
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

TEST_CASE("simulation: squad_always_run and unit speed scaling") {
    SimSetup setup;
    model::UnitPrototype car;
    car.speed = 120;
    setup.units["fast.e4p"] = car;
    model::UnitPrototype squad_proto;
    squad_proto.person.emplace().role = static_cast<std::int32_t>(PersonRole::Squad);
    setup.units["squad.e4p"] = squad_proto;

    bool always_run = true;
    SUBCASE("always run") { always_run = true; }
    SUBCASE("dynamic walk") { always_run = false; }
    setup.behaviour.squad_always_run = always_run;

    Simulation sim(setup);
    const ObjectId v = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "fast.e4p", "v", {0, 0, 0}, 0, PlayerId{1}});
    const auto* vm = sim.world().mover(v);
    REQUIRE(vm);
    CHECK(vm->params.max_speed == doctest::Approx(120.0f * (500.0f / 81.0f)));

    const ObjectId sq = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "squad.e4p", "sq", {0, 0, 0}, 0, PlayerId{1}});
    const ObjectId civ = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "civ", {0, 200, 0}, 0, kNoPlayer});
    sim.execute(cmd::MoveTo{sq, {1000, 0, 0}});
    sim.execute(cmd::MoveTo{civ, {1000, 200, 0}});
    sim.tick();
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(sq));
    REQUIRE(snap.find(civ));
    CHECK(snap.find(sq)->speed > 0);
    CHECK(snap.find(sq)->speed < 100);
    CHECK(((snap.find(sq)->pose.bits & kPoseRunning) != 0) == always_run);
    CHECK((snap.find(civ)->pose.bits & kPoseRunning) == 0);
    for (int i = 1; i < 20; ++i) sim.tick();
    CHECK(sim.world().mover(civ)->speed == doctest::Approx(100.0f));
    CHECK(sim.world().mover(sq)->speed == doctest::Approx(always_run ? 200.0f : 100.0f));

    sim.execute(cmd::SetEquipment{sq, model::kEquipShears});
    sim.execute(cmd::SetEquipment{civ, model::kEquipChainsaw});
    sim.tick();
    sim.write_snapshot(snap);
    CHECK(snap.find(civ)->speed == doctest::Approx(75.0f));
    CHECK(snap.find(sq)->speed == doctest::Approx(always_run ? 150.0f : 75.0f));
    CHECK(((snap.find(sq)->pose.bits & kPoseRunning) != 0) == always_run);
}
