// Unit actions of the legacy API in the simulation: doors and seats from unit
// prototypes, flying, houses, putting people in, going back to base, removal.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace oe;
using namespace oe::sim;

namespace {

// An ambulance 300 long and 120 wide: a person door at the front right, two rear doors.
model::UnitPrototype ambulance() {
    model::UnitPrototype u;
    u.type = 24; // VT_AMBULANCE_RTW
    u.mover_class = model::MoverClass::Truck;
    u.passengers = 2;
    u.transports = 1;
    u.doors = {
        {{80, -50, 60}, model::DoorUse::Person, false},
        {{-150, -40, 60}, model::DoorUse::Special, false},
        {{-150, 40, 60}, model::DoorUse::Special, false},
        {{20, 50, 60}, model::DoorUse::Equipment, false},
    };
    return u;
}

model::UnitPrototype helicopter() {
    model::UnitPrototype u;
    u.type = 22; // VT_AMBULANCE_RHC
    u.mover_class = model::MoverClass::Airplane;
    u.passengers = 2;
    u.transports = 1;
    return u;
}

model::UnitPrototype house() {
    model::UnitPrototype u;
    u.doors = {{{0, -300, 0}, model::DoorUse::None, true}};
    return u;
}

SimSetup unit_setup() {
    SimSetup s;
    s.units["rtw.e4p"] = ambulance();
    s.units["rhc.e4p"] = helicopter();
    s.units["house.e4p"] = house();
    s.vehicle_sizes["rtw.e4p"] = {300, 120};
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at,
               PlayerId owner = kNoPlayer) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, owner});
    return id;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

bool run_until_idle(Simulation& sim, ObjectId id, float seconds) {
    const auto ticks = static_cast<int>(seconds / sim.dt());
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        const Mover* m = sim.world().mover(id);
        if (!m || m->actions.empty()) {
            return true;
        }
    }
    return false;
}

std::vector<Action::Type> queue(const Simulation& sim, ObjectId id) {
    std::vector<Action::Type> out;
    for (const auto& a : sim.world().mover(id)->actions) {
        out.push_back(a.type);
    }
    return out;
}

} // namespace

TEST_CASE("unit actions: doors, seats and transport places come from the unit prototype") {
    Simulation sim(unit_setup());
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "RTW.e4p", "rtw", {0, 0, 0});
    REQUIRE(sim.unit(rtw));
    CHECK(sim.unit(rtw)->type == 24);
    const Mover* v = sim.world().mover(rtw);
    CHECK(v->max_passengers == 2);
    CHECK(v->max_transports == 1);

    // The person door is at the front right (heading +X: right is -Y), 60 outside.
    const auto door = sim.door_point(rtw, model::DoorUse::Person, {500, -500, 0});
    REQUIRE(door);
    CHECK(door->x == doctest::Approx(80));
    CHECK(door->y == doctest::Approx(-110));
    // Of two rear doors, the nearer one, behind the vehicle.
    const auto rear = sim.door_point(rtw, model::DoorUse::Special, {-500, 300, 0});
    REQUIRE(rear);
    CHECK(rear->x == doctest::Approx(-210));
    CHECK(rear->y == doctest::Approx(40));
    CHECK_FALSE(sim.door_point(rtw, model::DoorUse::Person, {0, 0, 0}, true)); // no entrance
    // Next to the box on the caller's side.
    const Vec3 side = sim.approach_point(rtw, {0, 1000, 0}, 30);
    CHECK(side.x == doctest::Approx(0));
    CHECK(side.y == doctest::Approx(90));

    // People walk to the person door to get in; the third finds no seat.
    const ObjectId a = spawn(sim, ObjectKind::Person, "", "a", {600, -600, 0});
    const ObjectId b = spawn(sim, ObjectKind::Person, "", "b", {650, -600, 0});
    const ObjectId c = spawn(sim, ObjectKind::Person, "", "c", {700, -600, 0});
    for (const ObjectId p : {a, b}) {
        sim.execute(cmd::EnterVehicle{p, rtw});
    }
    REQUIRE(run_until_idle(sim, a, 20));
    REQUIRE(run_until_idle(sim, b, 20));
    CHECK(sim.world().mover(rtw)->passengers == std::vector<ObjectId>{a, b});
    sim.execute(cmd::EnterVehicle{c, rtw});
    REQUIRE(run_until_idle(sim, c, 20));
    CHECK_FALSE(sim.world().mover(c)->vehicle);
    CHECK(distance_xy(pos(sim, c), *door) < 30); // it got to the door, then found no seat

    // Getting out: at the person door, side by side, never on top of each other.
    sim.execute(cmd::MoveTo{c, {2000, 2000, 0}});
    REQUIRE(run_until_idle(sim, c, 40));
    sim.execute(cmd::LeaveVehicle{a});
    sim.execute(cmd::LeaveVehicle{b});
    sim.tick();
    CHECK(sim.world().mover(rtw)->passengers.empty());
    CHECK(distance_xy(pos(sim, a), *door) < 100);
    CHECK(distance_xy(pos(sim, b), *door) < 100);
    CHECK(distance_xy(pos(sim, a), pos(sim, b)) >= 44);
}

TEST_CASE("unit actions: a person is put into a transport place") {
    Simulation sim(unit_setup());
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "rtw", {0, 0, 0});
    const ObjectId officer = spawn(sim, ObjectKind::Person, "", "officer", {-500, 0, 0});
    const ObjectId prisoner = spawn(sim, ObjectKind::Person, "", "prisoner", {-520, 50, 0});
    const ObjectId other = spawn(sim, ObjectKind::Person, "", "other", {-520, -50, 0});
    sim.execute(cmd::PutInVehicle{officer, rtw, prisoner});
    REQUIRE(run_until_idle(sim, officer, 20));
    CHECK(sim.world().mover(rtw)->transports == std::vector<ObjectId>{prisoner});
    CHECK(sim.world().mover(prisoner)->vehicle == rtw);
    CHECK((sim.world().flags(sim.world().slot(prisoner)) & kInVehicle) != 0);
    // One place only.
    sim.execute(cmd::PutInVehicle{officer, rtw, other});
    REQUIRE(run_until_idle(sim, officer, 20));
    CHECK_FALSE(sim.world().mover(other)->vehicle);
    // Nobody led: nothing to put in.
    sim.execute(cmd::PutInVehicle{other, rtw, kNoObject});
    REQUIRE(run_until_idle(sim, other, 20));
    CHECK(sim.world().mover(rtw)->transports.size() == 1);
    // Transported people ride along and get out like the crew.
    sim.execute(cmd::MoveTo{rtw, {600, 0, 0}});
    REQUIRE(run_until_idle(sim, rtw, 20));
    CHECK(distance_xy(pos(sim, prisoner), pos(sim, rtw)) < 1);
    sim.execute(cmd::LeaveVehicle{prisoner});
    sim.tick();
    CHECK(sim.world().mover(rtw)->transports.empty());
    CHECK_FALSE(sim.world().mover(prisoner)->vehicle);
}

TEST_CASE("unit actions: a helicopter takes off, flies and lands") {
    Simulation sim(unit_setup());
    const ObjectId heli = spawn(sim, ObjectKind::Vehicle, "rhc.e4p", "rhc", {0, 0, 0});
    const ObjectId medic = spawn(sim, ObjectKind::Person, "", "medic", {0, -200, 0});
    sim.execute(cmd::EnterVehicle{medic, heli});
    REQUIRE(run_until_idle(sim, medic, 20));
    REQUIRE(sim.world().mover(medic)->vehicle == heli);

    sim.execute(cmd::FlyTo{heli, {3000, 0, 0}, false, -1});
    bool airborne = false;
    for (int i = 0; i < 40; ++i) {
        sim.tick();
        airborne = airborne || sim.world().mover(heli)->airborne;
    }
    CHECK(airborne);
    CHECK((sim.world().flags(sim.world().slot(heli)) & kAirborne) != 0);
    // Nobody gets out in the air.
    sim.execute(cmd::LeaveVehicle{medic});
    sim.tick();
    CHECK(sim.world().mover(medic)->vehicle == heli);
    REQUIRE(run_until_idle(sim, heli, 60));
    CHECK(pos(sim, heli).x == doctest::Approx(3000));
    CHECK(pos(sim, heli).z == doctest::Approx(Simulation::kFlyHeight).epsilon(0.01));
    CHECK(sim.world().mover(heli)->airborne);
    CHECK(distance_xy(pos(sim, medic), pos(sim, heli)) < 1);

    // Land facing south (-Y); headings of FlyTo run from 0 to 2 pi.
    const float south = 1.5f * kPi;
    sim.execute(cmd::FlyTo{heli, {3500, 500, 0}, true, south});
    REQUIRE(run_until_idle(sim, heli, 60));
    CHECK_FALSE(sim.world().mover(heli)->airborne);
    CHECK(pos(sim, heli).z == doctest::Approx(0).epsilon(0.01));
    CHECK(std::abs(wrap_angle(sim.world().mover(heli)->heading - south)) < 0.05f);
    sim.execute(cmd::LeaveVehicle{medic});
    sim.tick();
    CHECK_FALSE(sim.world().mover(medic)->vehicle);

    // A ground vehicle does not fly.
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "rtw", {0, 1000, 0});
    sim.execute(cmd::FlyTo{rtw, {0, 3000, 0}});
    sim.tick();
    CHECK(sim.world().mover(rtw)->actions.empty());
    CHECK(pos(sim, rtw).y == doctest::Approx(1000));
}

TEST_CASE("unit actions: people go into a house and come out") {
    Simulation sim(unit_setup());
    const ObjectId h = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "house", {0, 0, 0});
    const ObjectId p = spawn(sim, ObjectKind::Person, "", "p", {0, -800, 0});
    const auto entrance = sim.door_point(h, model::DoorUse::None, pos(sim, p), true);
    REQUIRE(entrance);
    CHECK(entrance->y == doctest::Approx(-360));
    const auto inside = sim.door_point(h, model::DoorUse::None, pos(sim, p), true, -60);
    REQUIRE(inside);
    CHECK(inside->y == doctest::Approx(-240));

    sim.execute(cmd::MoveTo{p, *entrance});
    sim.execute(cmd::EnterHouse{p, h, ActionInsert::Append});
    sim.execute(cmd::MoveTo{p, {50, 0, 0}, ActionInsert::Append});
    CHECK(queue(sim, p) == std::vector{Action::Type::Move, Action::Type::EnterHouse, Action::Type::Move});
    REQUIRE(run_until_idle(sim, p, 30));
    CHECK(sim.world().mover(p)->house == h);
    CHECK((sim.world().flags(sim.world().slot(p)) & kInHouse) != 0);
    CHECK(distance_xy(pos(sim, p), {50, 0, 0}) < 1);

    sim.execute(cmd::MoveTo{p, *inside});
    sim.execute(cmd::LeaveHouse{p, h, ActionInsert::Append});
    REQUIRE(run_until_idle(sim, p, 30));
    CHECK_FALSE(sim.world().mover(p)->house);
    CHECK((sim.world().flags(sim.world().slot(p)) & kInHouse) == 0);
    CHECK(distance_xy(pos(sim, p), *entrance) < 1); // out of the door again

    // Only houses can be entered.
    sim.execute(cmd::EnterHouse{p, p});
    CHECK(sim.world().mover(p)->actions.empty());
}

TEST_CASE("unit actions: open house door and ceiling state") {
    Simulation sim(unit_setup());
    const ObjectId h = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "house", {0, 0, 0});
    const ObjectId p = spawn(sim, ObjectKind::Person, "", "p", {0, -800, 0});
    // System-only: a player's command changes nothing.
    sim.submit(CommandMessage{PlayerId{1}, cmd::ShowCeiling{h, false}});
    sim.tick();
    CHECK_FALSE(sim.world().house_state(h).ceiling_hidden);
    sim.execute(cmd::ShowCeiling{h, false});
    CHECK(sim.world().house_state(h).ceiling_hidden);
    sim.execute(cmd::ShowCeiling{p, false}); // not a house
    CHECK_FALSE(sim.world().house_state(p).ceiling_hidden);
    sim.execute(cmd::SetHouseState{h, 1, true, true});
    CHECK(sim.world().house_state(h).doors.at(1) == std::pair{true, true});
    sim.execute(cmd::SetHouseState{h, 0, true, true}); // doors are 1-based
    sim.execute(cmd::SetHouseState{h, 99, true, true});
    CHECK(sim.world().house_state(h).doors.size() == 1);
    sim.execute(cmd::Remove{h});
    CHECK(sim.world().house_state(h).doors.empty());
}

TEST_CASE("unit actions: going back to base and removing oneself") {
    SimSetup setup = unit_setup();
    setup.base = Vec3{2000, 0, 0};
    Simulation sim(setup);
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "rtw", {0, 0, 0});
    const ObjectId medic = spawn(sim, ObjectKind::Person, "", "medic", {0, -200, 0});
    sim.execute(cmd::EnterVehicle{medic, rtw});
    REQUIRE(run_until_idle(sim, medic, 20));
    sim.execute(cmd::ReturnToBase{rtw});
    bool removed = false;
    float closest = 1e9f;
    for (int i = 0; i < 600 && !removed; ++i) {
        closest = std::min(closest, distance_xy(pos(sim, rtw), *setup.base));
        sim.tick();
        removed = !sim.world().exists(rtw);
    }
    REQUIRE(removed);
    CHECK(closest < 300); // it drove there first
    CHECK_FALSE(sim.world().exists(medic));
    std::size_t removed_events = 0;
    for (const auto& e : sim.events()) {
        removed_events += std::holds_alternative<event::Removed>(e);
    }
    CHECK(removed_events == 2);

    // Without a base: gone at once. DeleteOwner waits for its turn in the queue.
    Simulation plain(unit_setup());
    const ObjectId car = spawn(plain, ObjectKind::Vehicle, "rtw.e4p", "car", {0, 0, 0});
    plain.execute(cmd::ReturnToBase{car});
    plain.tick();
    CHECK_FALSE(plain.world().exists(car));
    const ObjectId walker = spawn(plain, ObjectKind::Person, "", "walker", {0, 0, 0});
    plain.execute(cmd::Wait{walker, 1, ActionInsert::NewList});
    plain.execute(cmd::DeleteOwner{walker});
    for (int i = 0; i < 10; ++i) {
        plain.tick();
    }
    CHECK(plain.world().exists(walker));
    for (int i = 0; i < 20; ++i) {
        plain.tick();
    }
    CHECK_FALSE(plain.world().exists(walker));
    // Any object may remove itself, even one that never moves.
    const ObjectId prop = spawn(plain, ObjectKind::Object, "", "prop", {0, 0, 0});
    plain.execute(cmd::DeleteOwner{prop});
    plain.tick();
    CHECK_FALSE(plain.world().exists(prop));
}

TEST_CASE("unit actions: animations by name") {
    Simulation sim(SimSetup{});
    const ObjectId p = spawn(sim, ObjectKind::Person, "", "p", {0, 0, 0});
    sim.execute(cmd::SwitchAnim{p, "kneeldown"});
    sim.execute(cmd::Wait{p, 1});
    sim.execute(cmd::SwitchAnim{p, "KneelDown"});
    sim.tick();
    const std::uint32_t first = sim.world().mover(p)->animation;
    CHECK(sim.animation_name(first) == "kneeldown");
    REQUIRE(run_until_idle(sim, p, 3));
    CHECK(sim.world().mover(p)->animation == first); // same name, same index
    CHECK(sim.animation_name(0).empty());
    CHECK(sim.animation_name(999).empty());
}

TEST_CASE("unit actions: an InterruptAnim with a time shows its clip that long, then the old one") {
    Simulation sim(SimSetup{});
    const ObjectId p = spawn(sim, ObjectKind::Person, "", "p", {0, 0, 0});
    sim.execute(cmd::SwitchAnim{p, "idleequipped2"});
    sim.tick();
    const std::uint32_t before = sim.world().mover(p)->animation;
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(p));
    const std::uint8_t serial = snap.find(p)->pose.anim_serial;
    // Mission 16 (M16UseShears) cuts with the shears for 7 s: PushActionInterruptAnim(..., "usescissors", 7.0f, true).
    sim.execute(cmd::SwitchAnim{p, "usescissors", ActionInsert::Append, 1.0f});
    sim.tick();
    sim.write_snapshot(snap);
    CHECK(sim.animation_name(snap.find(p)->animation) == "usescissors");
    CHECK(snap.find(p)->pose.anim_serial != serial); // the view starts the clip from its beginning
    CHECK(sim.world().mover(p)->animation == before); // the person's own clip is kept
    REQUIRE(run_until_idle(sim, p, 3));
    sim.write_snapshot(snap);
    CHECK(snap.find(p)->animation == before);
    // Cut short by a new order: the old clip at once.
    sim.execute(cmd::SwitchAnim{p, "usescissors", ActionInsert::Append, 60.0f});
    sim.tick();
    sim.execute(cmd::MoveTo{p, {500, 0, 0}});
    sim.tick();
    sim.write_snapshot(snap);
    CHECK(snap.find(p)->animation == before);
}

TEST_CASE("unit actions: AddPassenger seats a person at once, until the vehicle is full") {
    Simulation sim(unit_setup());
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "rtw", {0, 0, 0}, PlayerId{1});
    const std::uint32_t seats = sim.world().mover(rtw)->max_passengers;
    REQUIRE(seats > 0);
    std::vector<ObjectId> crew;
    for (std::uint32_t i = 0; i <= seats; ++i) {
        crew.push_back(spawn(sim, ObjectKind::Person, "doc.e4p", "", {500, 0, 0}, PlayerId{1}));
        sim.execute(cmd::AddPassenger{rtw, crew.back()});
    }
    CHECK(sim.world().mover(rtw)->passengers.size() == seats);
    const Mover* first = sim.world().mover(crew.front());
    REQUIRE(first);
    CHECK(first->vehicle == rtw);
    CHECK((sim.world().flags(first->slot) & kHidden) != 0);
    CHECK(distance_xy(pos(sim, crew.front()), pos(sim, rtw)) < 1);
    CHECK_FALSE(sim.world().mover(crew.back())->vehicle); // no seat left
    sim.execute(cmd::AddPassenger{rtw, crew.front()}); // already inside: nothing changes
    CHECK(sim.world().mover(rtw)->passengers.size() == seats);
}
