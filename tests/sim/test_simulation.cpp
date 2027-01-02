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
using oe::sim::test::count_events;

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

    // A script-spawned squad-typed panel vehicle (e.g. Leitstelle_KH) is hidden
    // without an explicit SetCommandable(true) and selected by kSystemPlayer.
    const ObjectId kh_panel = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "desk", "FOXKH", {}, 0, kNoPlayer, true});
    sim.execute(cmd::SetHidden{kh_panel, true});
    CHECK(sim.selectable_by(kSystemPlayer, kh_panel));
    CHECK_FALSE(sim.selectable_by(kHostPlayer, kh_panel));
    sim.execute(cmd::SetCommandable{kh_panel, false});
    CHECK_FALSE(sim.selectable_by(kSystemPlayer, kh_panel));

    // A hidden non-squad vehicle remains unselectable even for scripts.
    const ObjectId hidden_wreck = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "wreck", "wreck", {}, 0, kNoPlayer, true});
    sim.execute(cmd::SetHidden{hidden_wreck, true});
    CHECK_FALSE(sim.selectable_by(kSystemPlayer, hidden_wreck));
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

TEST_CASE("simulation: vehicle collision follows changes during a walk") {
    SimSetup setup;
    setup.vehicle_sizes["truck"] = {400, 180};
    setup.units["marker"].collision = false;
    Simulation sim(setup);
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "crew", {0, -500, 0}, 0, PlayerId{1}});
    const ObjectId person = sim.world().find_by_name("crew");
    sim.submit(cmd::MoveTo{person, {}});
    sim.tick();
    REQUIRE_FALSE(sim.world().mover(person)->actions.empty());
    // The destination was clear when the order was issued.
    bool solid = true, leaves = false;
    SUBCASE("a truck stays on the destination") {}
    SUBCASE("a truck moves away again") { leaves = true; }
    SUBCASE("a non-colliding script marker") { solid = false; }
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, solid ? "truck" : "marker", "parked", {}, 0, kNoPlayer});
    const auto parked = sim.world().find_by_name("parked");
    const int departure = static_cast<int>(7 / sim.dt());
    for (int i = 0; i < static_cast<int>(30 / sim.dt()); ++i) {
        const bool waiting = solid && (!leaves || i < departure);
        if (leaves && i == departure) {
            sim.execute(cmd::SetPosition{parked, {1000, 0, 0}});
        }
        sim.tick();
        if (waiting) REQUIRE(position_of(sim, person).y <= -90);
        if (sim.world().mover(person)->actions.empty()) break;
    }
    REQUIRE(sim.world().mover(person)->actions.empty());
    REQUIRE(last_finished(sim));
    CHECK(last_finished(sim)->success == (!solid || leaves));
    if (!solid || leaves) CHECK(distance_xy(position_of(sim, person), {}) < 1);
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

TEST_CASE("simulation: a vehicle is straightened in its station bay between two others") {
    SimSetup setup;
    setup.vehicle_sizes["truck"] = {285, 119};
    Simulation sim(test::flat_map(), setup);
    // Neighbours 180 to either side, all facing along X; the middle one stands across the bay.
    for (const float y : {-180.f, 180.f}) {
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "truck", "", {0, y, 0}, 0, kNoPlayer});
    }
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "truck", "", {0, 0, 0}, 0.3f, kNoPlayer});
    const bool fits = sim.world().exists(car);
    REQUIRE(fits);
    Vec3 aim{-8000, 0, 0};
    float expected = 3.1415927f;
    SUBCASE("to face the other way, past both neighbours") {}
    SUBCASE("a turn that ends in the neighbours is given up") {
        aim = {0, 8000, 0};
        expected = 0.3f;
        sim.execute(cmd::SetHeading{car, 0});
    }
    sim.execute(cmd::TurnTo{car, aim});
    REQUIRE(run_until_idle(sim, car, 10));
    const float heading = sim.world().mover(car)->heading;
    CHECK(std::abs(std::remainder(heading - expected, 6.2831853f)) < (expected > 3 ? 0.05f : 0.5f));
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

TEST_CASE("simulation: dynamic squads run on approach to a vehicle task") {
    SimSetup setup;
    setup.behaviour.squad_always_run = false;
    setup.units["squad"].person.emplace().role = static_cast<std::int32_t>(PersonRole::Squad);
    Simulation sim(setup);
    const ObjectId v = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "v", {1200, 0, 0}, 0, PlayerId{1}});
    const ObjectId sq = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "squad", "sq", {}, 0, PlayerId{1}});
    sim.execute(cmd::MoveTo{sq, {1000, 0, 0}});
    CHECK(sim.movement_speed(sq) == 100);
    sim.execute(cmd::TurnTo{sq, {}, ActionInsert::Append});
    sim.execute(cmd::Wait{sq, 0.1f, ActionInsert::Append});
    SUBCASE("boarding") { sim.execute(cmd::EnterVehicle{sq, v, ActionInsert::Append}); }
    SUBCASE("equipment") { sim.execute(cmd::GetEquipment{sq, v, model::kEquipEmergencyCase}); }
    SUBCASE("scripted locker") {
        cmd::ExecuteCommand locker;
        locker.object = sq;
        locker.command = "OpenLocker";
        locker.target = v;
        locker.insert = ActionInsert::Append;
        sim.execute(locker);
    }
    CHECK(sim.movement_speed(sq) == 200);
    sim.tick();
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(sq));
    CHECK((snap.find(sq)->pose.bits & kPoseRunning) != 0);
    sim.execute(cmd::MoveTo{sq, {1000, 0, 0}});
    CHECK(sim.movement_speed(sq) == 100);
}

TEST_CASE("simulation: a person's explicit speed sets the run pace and zero stops travel") {
    SimSetup setup;
    SUBCASE("running") { setup.behaviour.squad_always_run = true; }
    SUBCASE("walking") { setup.behaviour.squad_always_run = false; }
    const float expected = setup.behaviour.squad_always_run ? 140.5f : 70.25f;
    Simulation sim(setup);
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "crew", {}, 0, PlayerId{1}});
    sim.execute(cmd::SetMaxSpeed{id, 140.5f});
    CHECK(sim.movement_speed(id) == doctest::Approx(expected));
    sim.execute(cmd::MoveTo{id, {1000, 0, 0}});
    for (int i = 0; i < 20; ++i) sim.tick();
    const auto at = position_of(sim, id);
    for (int i = 0; i < 20; ++i) sim.tick();
    CHECK(distance_xy(at, position_of(sim, id)) == doctest::Approx(expected));

    sim.execute(cmd::SetMaxSpeed{id, 0});
    const auto stopped = position_of(sim, id);
    for (int i = 0; i < 10; ++i) sim.tick();
    CHECK(sim.movement_speed(id) == 0);
    CHECK(distance_xy(stopped, position_of(sim, id)) == 0);
    sim.execute(cmd::SetMaxSpeed{id, 140.5f});
    sim.tick();
    CHECK(distance_xy(stopped, position_of(sim, id)) > 0);
}
