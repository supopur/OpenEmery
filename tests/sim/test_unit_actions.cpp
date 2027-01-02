// Unit actions of the legacy API in the simulation: doors and seats from unit
// prototypes, flying, houses, putting people in, going back to base, removal.
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/sim/water_air.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>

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
    u.doors = {{{0, -300, 0}, model::DoorUse::None, true, {}, {}, 7700, 0, {0, -1, 0}}};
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

TEST_CASE("unit actions: a parked vehicle turns past its neighbour but not into it") {
    Simulation sim(unit_setup());
    spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "parked", {0, 150, 0});
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "rtw.e4p", "new", {}, 0, kNoPlayer, true});
    sim.execute(cmd::SetPosition{id, {0, 0, 0}});
    SUBCASE("script sets facing at placement") {
        sim.execute(cmd::TurnTo{id, {-500, 0, 0}, ActionInsert::Append});
        REQUIRE(run_until_idle(sim, id, 4));
        CHECK(std::cos(sim.world().mover(id)->heading) < -0.999f);
        sim.execute(cmd::TurnTo{id, {500, 0, 0}});
        REQUIRE(run_until_idle(sim, id, 4));
        CHECK(std::cos(sim.world().mover(id)->heading) > 0.999f); // it fits once turned
    }
    SUBCASE("a turn that would end in the neighbour is given up") {
        sim.tick();
        sim.execute(cmd::TurnTo{id, {0, 500, 0}});
        REQUIRE(run_until_idle(sim, id, 4));
        CHECK(std::cos(sim.world().mover(id)->heading) > 0.5f);
    }
    SUBCASE("later, between its neighbours") {
        sim.tick();
        sim.execute(cmd::TurnTo{id, {-500, 0, 0}});
        REQUIRE(run_until_idle(sim, id, 4));
        CHECK(std::cos(sim.world().mover(id)->heading) < -0.999f);
    }
}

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

    // A person already at a specific door (e.g. driver's side or rear POS_G2) boards from there
    // instead of walking around to the vehicle's passenger door or middle.
    const ObjectId driver = spawn(sim, ObjectKind::Person, "", "driver", {100, 90, 0});
    sim.execute(cmd::EnterVehicle{driver, rtw});
    sim.tick();
    CHECK(sim.world().mover(driver)->vehicle == rtw);
}

TEST_CASE("unit actions: a firefighter reaching a far-side locker walks around the truck") {
    Simulation sim(unit_setup());
    const auto car = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "car", {});
    const auto crew = spawn(sim, ObjectKind::Person, "", "crew", {20, -300, 0}, PlayerId{1});
    Vec3 marker{20, 80, 0};
    SUBCASE("a marker just outside the body") {}
    SUBCASE("a marker inside the body") { marker.y = 50; }
    SUBCASE("another responder at the locker") {
        spawn(sim, ObjectKind::Person, "", "other", marker);
    }
    sim.execute(cmd::MoveTo{crew, marker});
    sim.execute(cmd::GetEquipment{crew, car, model::kEquipEmergencyCase});
    float clearance = 1000;
    for (int tick = 0; tick < 300; ++tick) {
        sim.tick();
        const auto p = pos(sim, crew);
        const float dx = std::max(0.0f, std::abs(p.x) - 150);
        const float dy = std::max(0.0f, std::abs(p.y) - 60);
        clearance = std::min(clearance, std::hypot(dx, dy));
        if (sim.world().mover(crew)->actions.empty()) break;
    }
    CHECK(clearance >= 17.99f);
    CHECK(pos(sim, crew).y >= 78);
    CHECK(sim.world().mover(crew)->equipment == model::kEquipEmergencyCase);
}

TEST_CASE("unit actions: a recessed passenger door leaves room for the whole person") {
    auto setup = unit_setup();
    setup.vehicle_sizes["rtw.e4p"] = {300, 200};
    setup.units.at("rtw.e4p").doors.front().position.x = 40; // a side door even on this wide truck
    Simulation sim(setup);
    const auto car = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "car", {});
    CHECK(sim.approach_point(car, {40, -95, 0}, 30).y == doctest::Approx(-130));
    const auto crew = spawn(sim, ObjectKind::Person, "", "crew", {});
    sim.execute(cmd::AddPassenger{car, crew});
    sim.execute(cmd::LeaveVehicle{crew});
    sim.tick();
    CHECK_FALSE(sim.world().mover(crew)->vehicle);
    CHECK(pos(sim, crew).y <= -118);
}

TEST_CASE("unit actions: a passenger can step into a narrow gap at the door") {
    Simulation sim(unit_setup());
    const auto car = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "car", {});
    spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "neighbour", {0, -180, 0});
    const auto crew = spawn(sim, ObjectKind::Person, "", "crew", {});
    sim.execute(cmd::AddPassenger{car, crew});
    sim.execute(cmd::LeaveVehicle{crew});
    sim.tick();
    REQUIRE_FALSE(sim.world().mover(crew)->vehicle);
    CHECK(pos(sim, crew).x == doctest::Approx(80));
    CHECK(pos(sim, crew).y <= -78);
    CHECK(pos(sim, crew).y >= -102);
}

TEST_CASE("unit actions: an escort at the rear loading point stays there to load a prisoner") {
    auto setup = unit_setup();
    SUBCASE("rear door") {}
    SUBCASE("rear of a car with only a crew door") { setup.units.at("rtw.e4p").doors.resize(1); }
    Simulation sim(setup);
    const auto car = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "car", {0, 0, 0});
    const Vec3 rear = sim.door_point(car, model::DoorUse::Special, {}, false, 60).value_or(Vec3{-210, 0, 0});
    const auto officer = spawn(sim, ObjectKind::Person, "", "officer", rear);
    const auto prisoner = spawn(sim, ObjectKind::Person, "", "prisoner", {-250, 50, 0});
    sim.execute(cmd::PutInVehicle{officer, car, prisoner});
    sim.tick();
    CHECK(sim.world().mover(prisoner)->vehicle == car);
    CHECK(distance_xy(pos(sim, officer), rear) < 1);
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

    // The requested landing axis is a fallback when the approach does not fit.
    const float south = 1.5f * kPi;
    sim.execute(cmd::FlyTo{heli, {3500, 500, 0}, true, south});
    REQUIRE(run_until_idle(sim, heli, 60));
    CHECK_FALSE(sim.world().mover(heli)->airborne);
    CHECK(pos(sim, heli).z == doctest::Approx(0).epsilon(0.01));
    CHECK(std::abs(wrap_angle(sim.world().mover(heli)->heading - kPi / 4)) < 0.05f);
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

TEST_CASE("unit actions: ordinary boarding cannot follow a helicopter into the air") {
    Simulation sim(unit_setup());
    const auto heli = spawn(sim, ObjectKind::Vehicle, "rhc.e4p", "rhc", {});
    const auto medic = spawn(sim, ObjectKind::Person, "", "medic", {0, -100, 0}, kHostPlayer);

    SUBCASE("a queued order reaches the nearby door after takeoff") {
        sim.execute(cmd::Wait{medic, 5});
        sim.execute(cmd::EnterVehicle{medic, heli, ActionInsert::Append});
        sim.execute(cmd::FlyTo{heli, {}, false, -1});
        REQUIRE(run_until_idle(sim, heli, 6));
        REQUIRE(sim.world().mover(heli)->airborne);
        REQUIRE_FALSE(sim.world().mover(medic)->actions.empty());
        REQUIRE(run_until_idle(sim, medic, 6));
    }
    SUBCASE("the flight starts during the walk to the door") {
        sim.execute(cmd::SetPosition{medic, {0, -1500, 0}});
        sim.execute(cmd::EnterVehicle{medic, heli});
        sim.tick();
        REQUIRE_FALSE(sim.world().mover(medic)->actions.empty());
        REQUIRE(sim.world().mover(medic)->actions.front().started);
        sim.execute(cmd::FlyTo{heli, {}, false, -1});
        REQUIRE(run_until_idle(sim, heli, 6));
        REQUIRE(sim.world().mover(heli)->airborne);
        REQUIRE(run_until_idle(sim, medic, 30));
    }
    SUBCASE("a script placed the helicopter aloft before its first flight step") {
        sim.execute(cmd::SetPosition{heli, {0, 0, Simulation::kFlyHeight}});
        const Vec3 start{0, -1500, 0};
        sim.execute(cmd::SetPosition{medic, start});
        sim.execute(cmd::EnterVehicle{medic, heli});
        sim.tick();
        CHECK(sim.world().mover(medic)->actions.empty());
        CHECK(pos(sim, medic) == start);
    }
    CHECK_FALSE(sim.world().mover(medic)->vehicle);
    CHECK(sim.world().mover(heli)->passengers.empty());
    CHECK((sim.world().flags(sim.world().slot(medic)) & (kHidden | kInVehicle)) == 0);
    CHECK(pos(sim, medic).z == doctest::Approx(0));
}

TEST_CASE("unit actions: manual loading needs a grounded helicopter at the start and the door") {
    auto setup = unit_setup();
    setup.units["phc.e4p"] = helicopter();
    setup.units.at("phc.e4p").type = model::vehicle_type::kPoliceHeli;
    Simulation sim(setup);
    const auto heli = spawn(sim, ObjectKind::Vehicle, "phc.e4p", "phc", {});
    const Vec3 start{0, -1500, 0};
    const auto officer = spawn(sim, ObjectKind::Person, "", "officer", start, kHostPlayer);
    const auto prisoner = spawn(sim, ObjectKind::Person, "", "prisoner", {50, -1500, 0});
    sim.execute(cmd::PutInVehicle{officer, heli, prisoner});

    SUBCASE("already aloft when the order starts") {
        sim.execute(cmd::SetPosition{heli, {0, 0, Simulation::kFlyHeight}});
        sim.tick();
        CHECK(sim.world().mover(officer)->actions.empty());
        CHECK(pos(sim, officer) == start);
    }
    SUBCASE("takes off while the officer approaches") {
        sim.tick();
        REQUIRE_FALSE(sim.world().mover(officer)->actions.empty());
        REQUIRE(sim.world().mover(officer)->actions.front().started);
        sim.execute(cmd::FlyTo{heli, {}, false, -1});
        REQUIRE(run_until_idle(sim, heli, 6));
        REQUIRE(sim.world().mover(heli)->airborne);
        REQUIRE(run_until_idle(sim, officer, 30));
    }
    SUBCASE("remains on the ground") {
        REQUIRE(run_until_idle(sim, officer, 30));
        CHECK(sim.world().mover(heli)->transports == std::vector{prisoner});
        CHECK(sim.world().mover(prisoner)->vehicle == heli);
        return;
    }
    CHECK_FALSE(sim.world().mover(prisoner)->vehicle);
    CHECK(sim.world().mover(heli)->transports.empty());
    CHECK((sim.world().flags(sim.world().slot(prisoner)) & (kHidden | kInVehicle)) == 0);
}

TEST_CASE("unit actions: a grounded helicopter accepts boarding after landing") {
    Simulation sim(unit_setup());
    const auto heli = spawn(sim, ObjectKind::Vehicle, "rhc.e4p", "rhc", {});
    SUBCASE("a completed flight") {
        sim.execute(cmd::FlyTo{heli, {}, false, -1});
        REQUIRE(run_until_idle(sim, heli, 6));
        REQUIRE(sim.world().mover(heli)->airborne);
        sim.execute(cmd::FlyTo{heli, {}, true, -1});
        REQUIRE(run_until_idle(sim, heli, 10));
        REQUIRE_FALSE(sim.world().mover(heli)->airborne);
    }
    SUBCASE("a script returns a hovering helicopter to the ground") {
        sim.execute(cmd::FlyTo{heli, {}, false, -1});
        REQUIRE(run_until_idle(sim, heli, 6));
        REQUIRE(sim.world().mover(heli)->airborne);
        sim.execute(cmd::SetPosition{heli, {}});
    }
    SUBCASE("parked at the helicopter ground clearance limit") {
        sim.execute(cmd::SetPosition{heli, {0, 0, kHeliGroundClearance}});
        REQUIRE(pos(sim, heli).z == doctest::Approx(kHeliGroundClearance));
    }
    REQUIRE(helicopter_on_ground(sim, heli));
    const auto medic = spawn(sim, ObjectKind::Person, "", "medic", {0, -100, 0}, kHostPlayer);
    sim.execute(cmd::EnterVehicle{medic, heli});
    REQUIRE(run_until_idle(sim, medic, 10));
    CHECK(sim.world().mover(medic)->vehicle == heli);
    CHECK(sim.world().mover(heli)->passengers == std::vector{medic});
    CHECK_FALSE(sim.world().mover(heli)->airborne);
    CHECK((sim.world().flags(sim.world().slot(heli)) & kAirborne) == 0);
    sim.execute(cmd::LeaveVehicle{medic});
    REQUIRE(run_until_idle(sim, medic, 5));
    CHECK_FALSE(sim.world().mover(medic)->vehicle);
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

    // LeaveHouse with a different house id does not leave the current house.
    const ObjectId other_h = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "other_house", {600, 0, 0});
    sim.execute(cmd::MoveTo{p, *entrance});
    sim.execute(cmd::EnterHouse{p, h, ActionInsert::Append});
    REQUIRE(run_until_idle(sim, p, 30));
    REQUIRE(sim.world().mover(p)->house == h);
    sim.execute(cmd::LeaveHouse{p, other_h});
    REQUIRE(run_until_idle(sim, p, 10));
    CHECK(sim.world().mover(p)->house == h);
    sim.execute(cmd::LeaveHouse{p, h});
    REQUIRE(run_until_idle(sim, p, 30));
    CHECK_FALSE(sim.world().mover(p)->house);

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
    sim.execute(cmd::SetHouseState{h, 7700, true, true});
    CHECK(sim.world().house_state(h).doors.at(7700) == std::pair{true, true});
    sim.execute(cmd::SetHouseState{h, 0, true, true}); // no such child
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

TEST_CASE("unit actions: interrupt a run for one pass of a shared clip then restore the previous pose") {
    SimSetup setup;
    setup.person_actions.clip_seconds["cough"] = 0.5f;
    Simulation sim(setup);
    const ObjectId p = spawn(sim, ObjectKind::Person, "", "p", {});
    sim.execute(cmd::SetObjectAnimation{p, cmd::AnimOp::Play, "idle"});
    sim.execute(cmd::MoveTo{p, {1000, 0, 0}});
    for (int i = 0; i < 10; ++i) sim.tick();
    REQUIRE(sim.world().mover(p)->speed > 0);
    sim.execute(cmd::SwitchAnim{p, "Cough", ActionInsert::NewList, 0});
    Snapshot snap;
    for (int i = 0; i < 9; ++i) {
        sim.tick();
        sim.write_snapshot(snap);
        const auto* state = snap.find(p);
        REQUIRE(state);
        CHECK(state->speed == 0);
        CHECK((state->pose.bits & kPoseActionClip) != 0);
        CHECK(sim.animation_name(state->animation) == "Cough");
    }
    sim.tick();
    sim.write_snapshot(snap);
    CHECK((snap.find(p)->pose.bits & kPoseActionClip) == 0);
    CHECK(sim.animation_name(snap.find(p)->animation) == "idle");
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
    sim.execute(cmd::SetHidden{crew.front(), false});
    CHECK((sim.world().flags(first->slot) & kHidden) != 0);
    CHECK(first->vehicle == rtw);
    CHECK(distance_xy(pos(sim, crew.front()), pos(sim, rtw)) < 1);
    CHECK_FALSE(sim.world().mover(crew.back())->vehicle); // no seat left
    sim.execute(cmd::AddPassenger{rtw, crew.front()}); // already inside: nothing changes
    CHECK(sim.world().mover(rtw)->passengers.size() == seats);
}

TEST_CASE("open house: an inner lock does not lock the entrance") {
    auto setup = unit_setup();
    auto& doors = setup.units.at("house.e4p").doors;
    auto& inner = doors.emplace_back();
    inner.id = 7720;
    inner.initially_locked = true;
    Simulation sim(setup);
    const auto house = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "house", {});
    REQUIRE(sim.world().house_state(house).doors.at(7720).second);
    CHECK_FALSE(sim.world().house_state(house).doors.contains(7700));
    CHECK((sim.object_flags(house) & 2) == 0);
    sim.execute(cmd::SetHouseState{house, 7720, true, false});
    CHECK_FALSE(sim.world().house_state(house).doors.at(7720).second);
}

TEST_CASE("open house: grouped leaves rotate with the building and share locks") {
    auto setup = unit_setup();
    auto& doors = setup.units.at("house.e4p").doors;
    doors = {{{-10, 100, 25}, model::DoorUse::None, true, {}, {}, 42, 3, {0, 1, 0}},
             {{10, 100, 25}, model::DoorUse::None, true, {}, {}, 88, 3, {0, 1, 0}},
             {{200, 0, 0}, model::DoorUse::None, true, {}, {}, 77}};
    Simulation sim(setup);
    const auto h = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "house.e4p", "house", {10, 20, 30}, 1.5707963f, {}});
    const auto front = sim.door_point(h, model::DoorUse::None, {10, 220, 30}, true);
    REQUIRE(front);
    CHECK(front->x == doctest::Approx(-150));
    CHECK(front->y == doctest::Approx(20));
    CHECK(front->z == doctest::Approx(55));
    CHECK(sim.house_door_point(h, 88, 60) == front);
    CHECK_FALSE(sim.house_door_point(h, 1, 60));
    sim.execute(cmd::SetObjectFlags{h, 66});
    CHECK(sim.world().house_state(h).doors.at(88).second);
    sim.execute(cmd::ShowCeiling{h, false});
    CHECK(sim.world().house_state(h).doors.at(42).second);
    sim.execute(cmd::SetHouseState{h, 88, true, false});
    CHECK(sim.object_flags(h) == 64);
    CHECK(sim.world().house_state(h).doors.at(42).first);
    CHECK_FALSE(sim.world().house_state(h).doors.contains(77));
}

TEST_CASE("open house: walking height follows the raised landing and ramp from entry to exit") {
    model::Map map;
    map.terrain = {17, 17, 128, {-1024, -1024}, std::vector<float>(17 * 17, 0)};
    map.cell_grid.resize(256 * 256);
    auto& building = map.objects.emplace_back();
    building.id = 41;
    building.kind = model::MapObjectKind::OpenHouse;
    building.prototype = "House.e4p";
    building.position = {100, -50, 20};
    building.rotation = rotation_z(kPi / 2);
    building.bounds = {{-200, -250, 20}, {400, 150, 300}};
    auto setup = unit_setup();
    // The entrance pivot is at local z=0. The floor is above both it and the terrain.
    auto& floor = setup.interior_meshes["house.e4p"].emplace_back();
    floor.vertices = {{-200, -300, 32}, {200, -300, 32}, {-200, -100, 32}, {200, -100, 32},
                      {-200, 100, 72},  {200, 100, 72},  {-200, 300, 72},  {200, 300, 72}};
    floor.indices = {0, 1, 3, 0, 3, 2, 2, 3, 5, 2, 5, 4, 4, 5, 7, 4, 7, 6};
    Simulation sim(map, setup);
    const ObjectId home{41};
    const Vec3 front{460, -50, 0}, landing{340, -50, 0}, goal{-100, -50, 0};
    const auto walker = spawn(sim, ObjectKind::Person, "", "walker", front);
    sim.execute(cmd::EnterHouse{walker, home});
    REQUIRE(run_until_idle(sim, walker, 5));
    REQUIRE(sim.world().mover(walker)->house == home);
    CHECK(distance_xy(pos(sim, walker), landing) < 1);
    CHECK(pos(sim, walker).z == doctest::Approx(52));

    sim.execute(cmd::MoveTo{walker, goal}); // a click at terrain height
    bool on_ramp = false;
    for (int i = 0; i < 600; ++i) {
        sim.tick();
        const auto p = pos(sim, walker);
        const float rise = std::clamp(200.f - p.x, 0.f, 200.f) * 0.2f;
        if (rise > 0 && rise < 40) on_ramp = true;
        REQUIRE(p.z == doctest::Approx(52 + rise));
        if (sim.world().mover(walker)->actions.empty()) break;
    }
    CHECK(on_ramp);
    CHECK(distance_xy(pos(sim, walker), goal) < 1);
    CHECK(sim.ground_height(goal.x, goal.y) == doctest::Approx(0));
    sim.execute(cmd::MoveTo{walker, landing});
    sim.execute(cmd::LeaveHouse{walker, home, ActionInsert::Append});
    REQUIRE(run_until_idle(sim, walker, 15));
    CHECK_FALSE(sim.world().mover(walker)->house);
    CHECK(distance_xy(pos(sim, walker), front) < 1);
    CHECK(pos(sim, walker).z == doctest::Approx(0));
}

TEST_CASE("open house: walking height stays on the occupant's floor without a navigation mesh") {
    auto setup = unit_setup();
    auto& parts = setup.interior_meshes["house.e4p"];
    const auto layer = [&](float z, bool walkable) {
        parts.push_back({{{-200, -300, z}, {200, -300, z}, {0, 300, z}}, {0, 1, 2}, walkable});
    };
    layer(5, false); // a blocker, not a floor
    layer(10, true);
    parts.back().indices = {0, 2, 1}; // underside of the lower slab
    layer(15, true);
    parts.back().indices = {0, 1, 3}; // invalid triangle
    layer(40, true);
    layer(240, true);
    Simulation sim(setup);
    const auto home = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "home", {});
    const auto walk = [&](const char* name, float start, bool inside, float expected) {
        const auto person = spawn(sim, ObjectKind::Person, "", name, {0, -180, start});
        if (inside) {
            sim.execute(cmd::SetPersonBehaviour{person, cmd::BehaviourSetting::EnteredHouse,
                                                0, false, {}, home});
        }
        sim.execute(cmd::MoveTo{person, {0, 100, 0}});
        REQUIRE(run_until_idle(sim, person, 10));
        CHECK(pos(sim, person).y == doctest::Approx(100));
        CHECK(pos(sim, person).z == doctest::Approx(expected));
    };
    walk("outside", 0, false, 0);
    walk("downstairs", 0, true, 40);
    walk("upstairs", 240, true, 240);
}

TEST_CASE("open house: floor height near a point prefers the floor at that height") {
    auto setup = unit_setup();
    auto& floor = setup.interior_meshes["house.e4p"].emplace_back();
    floor.vertices = {{-200, -200, 140}, {200, -200, 140}, {-200, 200, 140}, {200, 200, 140}};
    floor.indices = {0, 1, 3, 0, 3, 2};
    Simulation sim(setup);
    spawn(sim, ObjectKind::OpenHouse, "house.e4p", "home", {});
    CHECK(sim.ground_height(0, 0) == doctest::Approx(0));
    CHECK(sim.floor_height_near({0, 0, 140}) == doctest::Approx(140));
    CHECK(sim.floor_height_near({0, 0, 0}) == doctest::Approx(0));
    CHECK(sim.floor_height_near({400, 0, 140}) == doctest::Approx(0));
}

TEST_CASE("open house: placement lock, distance and removal prevent crossing and dependent walks") {
    model::Map map;
    auto& o = map.objects.emplace_back();
    o.id = 41;
    o.kind = model::MapObjectKind::OpenHouse;
    o.prototype = "house.e4p";
    o.object_flags = 194;
    o.rotation = rotation_z(0);
    Simulation sim(map, unit_setup());
    const ObjectId h{41};
    const Vec3 front{0, -360, 0};
    const ObjectId p = spawn(sim, ObjectKind::Person, "", "p", front);
    const auto enter = [&] {
        sim.execute(cmd::EnterHouse{p, h});
        sim.execute(cmd::MoveTo{p, {0, 0, 0}, ActionInsert::Append});
    };
    enter();
    sim.tick();
    CHECK(queue(sim, p).empty());
    CHECK(pos(sim, p) == front);
    sim.execute(cmd::SetObjectFlags{h, 192});
    sim.execute(cmd::SetPosition{p, {0, -900, 0}});
    enter();
    sim.tick();
    CHECK(queue(sim, p).empty());
    CHECK_FALSE(sim.world().mover(p)->house);
    sim.execute(cmd::SetPosition{p, front});
    enter();
    sim.tick();
    REQUIRE_FALSE(queue(sim, p).empty());
    sim.execute(cmd::Remove{h});
    sim.tick();
    CHECK(queue(sim, p).empty());
    CHECK_FALSE(sim.world().mover(p)->house);
}

TEST_CASE("open house: a full doorway delays entry and the last squad departure closes the roof") {
    auto setup = unit_setup();
    setup.units["crew"].person.emplace();
    setup.units["crew"].person->role = static_cast<int>(PersonRole::Squad);
    Simulation sim(setup);
    const auto h = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "house", {});
    const auto ff = spawn(sim, ObjectKind::Person, "crew", "ff", {0, -360, 0});
    const auto other = spawn(sim, ObjectKind::Person, "crew", "other", {50, -360, 0});
    const auto inside = [&](ObjectId person, bool enter) {
        sim.execute(cmd::SetPersonBehaviour{person, cmd::BehaviourSetting::EnteredHouse,
                                            0, false, {}, enter ? h : kNoObject});
    };
    ObjectId centre;
    for (int i = -2; i <= 2; ++i) {
        const auto civ = spawn(sim, ObjectKind::Person, "", "civ", {45.f * static_cast<float>(i), -240, 0});
        inside(civ, true);
        if (i == 0) centre = civ;
    }
    sim.execute(cmd::EnterHouse{ff, h});
    for (int i = 0; i < 10; ++i) sim.tick();
    CHECK_FALSE(queue(sim, ff).empty()); // waits for room, the order is kept
    CHECK_FALSE(sim.world().mover(ff)->house);
    sim.execute(cmd::Remove{centre});
    sim.tick();
    CHECK_FALSE(sim.world().mover(ff)->house); // still walking through
    REQUIRE(run_until_idle(sim, ff, 5));
    REQUIRE(sim.world().mover(ff)->house == h);
    CHECK((sim.world().flags(sim.world().slot(h)) & kRoofOff) != 0);
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    REQUIRE_FALSE(snapshot.child_states.empty());
    REQUIRE_FALSE(snapshot.child_states.front().doors.empty());
    CHECK(snapshot.child_states.front().doors.front().open);
    inside(other, true);
    sim.tick();
    sim.execute(cmd::LeaveHouse{ff, {}});
    REQUIRE(run_until_idle(sim, ff, 5));
    CHECK((sim.world().flags(sim.world().slot(h)) & kRoofOff) != 0);
    inside(other, false);
    sim.tick();
    CHECK((sim.world().flags(sim.world().slot(h)) & kRoofOff) == 0);
    sim.write_snapshot(snapshot);
    CHECK_FALSE(snapshot.child_states.front().doors.front().open);
}

TEST_CASE("open house: a doorway that stays full lets the walker in after a wait") {
    Simulation sim(unit_setup());
    const auto h = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "house", {});
    for (int i = -2; i <= 2; ++i) {
        const auto civ = spawn(sim, ObjectKind::Person, "", "civ", {45.f * static_cast<float>(i), -240, 0});
        sim.execute(cmd::SetPersonBehaviour{civ, cmd::BehaviourSetting::EnteredHouse,
                                            0, false, {}, h});
    }
    const auto p = spawn(sim, ObjectKind::Person, "", "p", {0, -360, 0});
    sim.execute(cmd::EnterHouse{p, h});
    REQUIRE(run_until_idle(sim, p, 20));
    CHECK(sim.world().mover(p)->house == h);
}

TEST_CASE("open house: getting out never strands anybody") {
    auto setup = unit_setup();
    setup.units["bare.e4p"] = model::UnitPrototype{};
    setup.units["high.e4p"] = house();
    setup.units["high.e4p"].doors.front().position.z = 300;
    Simulation sim(setup);
    const auto assign = [&](ObjectId person, ObjectId h) {
        sim.execute(cmd::SetPersonBehaviour{person, cmd::BehaviourSetting::EnteredHouse,
                                            0, false, {}, h});
    };
    const auto bare = spawn(sim, ObjectKind::OpenHouse, "bare.e4p", "bare", {});
    const auto high = spawn(sim, ObjectKind::OpenHouse, "high.e4p", "high", {2000, 0, 0});
    const auto locked = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "locked", {4000, 0, 0});
    sim.execute(cmd::SetHouseState{locked, 7700, false, true});
    for (const auto h : {bare, high, locked}) {
        // Put inside by a script, far from any door.
        const auto p = spawn(sim, ObjectKind::Person, "", "p", {0, 900, 0});
        assign(p, h);
        sim.execute(cmd::LeaveHouse{p, {}});
        REQUIRE(run_until_idle(sim, p, 20));
        CHECK_FALSE(sim.world().mover(p)->house);
        CHECK((sim.world().flags(sim.world().slot(p)) & kInHouse) == 0);
    }
    CHECK(sim.world().house_state(locked).doors.at(7700).second); // the lock stays
    const auto p = spawn(sim, ObjectKind::Person, "", "p", {0, 900, 0});
    sim.execute(cmd::EnterHouse{p, bare});
    REQUIRE(run_until_idle(sim, p, 5));
    CHECK(sim.world().mover(p)->house == bare);
}

TEST_CASE("open house: only people who walked in are hidden under the roof") {
    Simulation sim(unit_setup());
    const auto h = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "house", {});
    const auto walker = spawn(sim, ObjectKind::Person, "", "walker", {0, -360, 0});
    const auto assigned = spawn(sim, ObjectKind::Person, "", "assigned", {900, 900, 500});
    sim.execute(cmd::SetPersonBehaviour{assigned, cmd::BehaviourSetting::EnteredHouse,
                                        0, false, {}, h});
    sim.execute(cmd::EnterHouse{walker, h});
    REQUIRE(run_until_idle(sim, walker, 5));
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    REQUIRE(snapshot.find(walker));
    REQUIRE(snapshot.find(assigned));
    CHECK((snapshot.find(walker)->flags & kHidden) != 0);
    CHECK((snapshot.find(assigned)->flags & kHidden) == 0);
    sim.execute(cmd::InjurePerson{walker});
    sim.tick();
    sim.write_snapshot(snapshot);
    CHECK((snapshot.find(walker)->flags & kHidden) == 0); // a casualty stays in sight
}

TEST_CASE("open house: a script cannot shut the roof over squad members") {
    auto setup = unit_setup();
    setup.units["crew"].person.emplace();
    setup.units["crew"].person->role = static_cast<int>(PersonRole::Squad);
    Simulation sim(setup);
    const auto h = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "house", {});
    const auto ff = spawn(sim, ObjectKind::Person, "crew", "ff", {0, -360, 0});
    const auto roof_off = [&] { return (sim.world().flags(sim.world().slot(h)) & kRoofOff) != 0; };
    sim.execute(cmd::EnterHouse{ff, h});
    REQUIRE(run_until_idle(sim, ff, 5));
    sim.execute(cmd::ShowCeiling{h, false});
    sim.execute(cmd::ShowCeiling{h, true});
    CHECK(roof_off());
    sim.execute(cmd::ShowCeiling{h, true, true, true, cmd::CeilingOp::Close});
    CHECK(roof_off());
    sim.execute(cmd::LeaveHouse{ff, {}});
    REQUIRE(run_until_idle(sim, ff, 5));
    CHECK_FALSE(roof_off());
    // Released without closing at once: an empty house still closes.
    sim.execute(cmd::ShowCeiling{h, false});
    sim.execute(cmd::ShowCeiling{h, true, true, false});
    sim.tick();
    CHECK_FALSE(roof_off());
}

TEST_CASE("open house: axe work succeeds where no door is locked") {
    Simulation sim(unit_setup());
    const auto h = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "house", {});
    const auto p = spawn(sim, ObjectKind::Person, "", "p", {0, -360, 0});
    sim.execute(cmd::SetEquipment{p, model::kEquipFireAxe});
    sim.execute(cmd::UseEquipment{p, h, 0, {}, 0.1f});
    bool succeeded = false;
    for (int i = 0; i < 60 && !succeeded; ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            const auto* f = std::get_if<event::ActionFinished>(&e);
            succeeded = succeeded || (f && f->object == p && f->action == Action::Type::UseEquipment && f->success);
        }
    }
    CHECK(succeeded);
}

TEST_CASE("unit actions: a returning patrol at a two-lane map gate can leave with its passenger") {
    SimSetup setup = unit_setup();
    setup.base = Vec3{360, 20, 0};
    setup.entry_lanes.emplace_back(Vec3{}, Vec3{0, -1500, 0});
    Simulation sim(setup);
    const auto car = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "car", {});
    const auto person = spawn(sim, ObjectKind::Person, "", "passenger", {});
    sim.execute(cmd::AddPassenger{car, person});
    REQUIRE(sim.world().mover(person)->vehicle == car);
    sim.execute(cmd::ReturnToBase{car});
    sim.tick();
    CHECK_FALSE(sim.world().exists(car));
    CHECK_FALSE(sim.world().exists(person));
}

TEST_CASE("unit actions: non-finite MoveTo and MoveWithHose targets are rejected") {
    Simulation sim(unit_setup());
    const auto p = spawn(sim, ObjectKind::Person, "", "p", {0, 0, 0});
    const auto v = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "rtw", {300, 0, 0});
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    auto has_rejected = [&] {
        sim.tick();
        return std::ranges::any_of(sim.events(), [](const auto& e) {
            return std::holds_alternative<event::CommandRejected>(e);
        });
    };

    sim.execute(cmd::MoveTo{p, {nan, 0, 0}});
    CHECK(sim.world().mover(p)->actions.empty());
    CHECK(has_rejected());

    sim.execute(cmd::MoveTo{p, {0, inf, 0}});
    CHECK(sim.world().mover(p)->actions.empty());
    CHECK(has_rejected());

    sim.execute(cmd::MoveWithHose{p, {0, 0, -inf}});
    CHECK(sim.world().mover(p)->actions.empty());
    CHECK(has_rejected());

    sim.execute(cmd::MoveWithHose{v, {100, 0, 0}});
    CHECK(sim.world().mover(v)->actions.empty());
    CHECK(has_rejected());
}

TEST_CASE("open house: non-squad person crossing doorway closes door when no squad is inside") {
    Simulation sim(unit_setup());
    const auto h = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "house", {});
    const auto civ = spawn(sim, ObjectKind::Person, "", "civ", {0, -360, 0});

    sim.execute(cmd::EnterHouse{civ, h});
    REQUIRE(run_until_idle(sim, civ, 10));
    CHECK(sim.world().mover(civ)->house == h);
    REQUIRE(sim.world().house_state(h).doors.contains(7700));
    CHECK_FALSE(sim.world().house_state(h).doors.at(7700).first);

    sim.execute(cmd::LeaveHouse{civ, {}});
    REQUIRE(run_until_idle(sim, civ, 10));
    CHECK_FALSE(sim.world().mover(civ)->house);
    CHECK_FALSE(sim.world().house_state(h).doors.at(7700).first);
}

TEST_CASE("open house: placed residents start under the roof regardless of map order") {
    model::Map map;
    for (unsigned i = 1; i <= 5; ++i) {
        auto& person = map.objects.emplace_back();
        person.id = i;
        person.kind = model::MapObjectKind::Person;
        person.position = {100, 100, 10};
    }
    map.objects[1].name = "notinhouse";
    map.objects[2].position.x = 299; // on the outer edge
    map.objects[3].position.z = 500;
    map.objects[4].path = "street";
    auto& building = map.objects.emplace_back();
    building.id = 6;
    building.kind = model::MapObjectKind::OpenHouse;
    building.prototype = "house.e4p";
    building.position = {100, 100, 0};
    building.rotation = rotation_z(0);
    building.bounds = {{-100, -200, 0}, {300, 400, 15}};
    Simulation sim(map, unit_setup());
    const ObjectId resident{1}, home{6};
    CHECK(sim.world().mover(resident)->house == home);
    for (unsigned i = 2; i <= 5; ++i) CHECK_FALSE(sim.world().mover(ObjectId{i})->house);
    Snapshot view;
    sim.write_snapshot(view);
    REQUIRE(view.find(resident));
    CHECK((view.find(resident)->flags & kHidden) != 0);
    CHECK((sim.world().flags(sim.world().slot(resident)) & kHidden) == 0);
    sim.execute(cmd::ShowCeiling{home, false});
    sim.write_snapshot(view);
    CHECK((view.find(resident)->flags & kHidden) == 0);
}

TEST_CASE("open house: scripted entry takes priority over a gangster's automatic flight") {
    Simulation sim(unit_setup());
    const auto home = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "home", {});
    const auto guard = spawn(sim, ObjectKind::Person, "", "guard", {0, -360, 0});
    sim.execute(cmd::SetPersonValue{guard, PersonValue::Role, static_cast<float>(PersonRole::Gangster)});
    sim.execute(cmd::SetPersonBehaviour{guard, cmd::BehaviourSetting::Behaviour,
                                        static_cast<float>(GangsterBehaviour::GuardHostage), false, {}});
    sim.execute(cmd::SetPersonBehaviour{guard, cmd::BehaviourSetting::Fleeing, 0, true, {}});
    sim.execute(cmd::EnterHouse{guard, home, ActionInsert::NewList});
    sim.execute(cmd::MoveTo{guard, {0, 0, 0}, ActionInsert::Append});
    REQUIRE(run_until_idle(sim, guard, 10));
    CHECK(sim.world().mover(guard)->house == home);
    CHECK_FALSE(sim.persons().find(guard)->fleeing);
    CHECK(distance_xy(pos(sim, guard), {}) < 30);
}

TEST_CASE("extinguish: person inside an open house cannot fight an outside fire") {
    SimSetup setup = unit_setup();
    model::FirePrototype prop_fire;
    model::FireChildSpec fc;
    fc.name = "main";
    fc.material = "wood";
    prop_fire.children.push_back(fc);
    setup.fire.prototypes["prop.e4p"] = prop_fire;

    Simulation sim(setup);
    const auto home = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "home", {});
    const auto prop = spawn(sim, ObjectKind::Object, "prop.e4p", "prop", {400, 0, 0});
    sim.execute(cmd::SetFireValue{prop, {}, FireValue::Temperature, 1000.0f});
    const auto ff = spawn(sim, ObjectKind::Person, "", "ff", {0, -360, 0});
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireExtinguisher});
    sim.execute(cmd::EnterHouse{ff, home, ActionInsert::NewList});
    REQUIRE(run_until_idle(sim, ff, 10));
    REQUIRE(sim.world().mover(ff)->house == home);

    sim.execute(cmd::ExtinguishAction{ff, prop, {}, {}, Agent::WaterSpray, ExtinguishMode::Hand});
    sim.tick();
    CHECK(sim.world().mover(ff)->actions.empty());
}

TEST_CASE("extinguish: person in reach starts fighting from current position without moving") {
    SimSetup setup = unit_setup();
    model::FirePrototype prop_fire;
    model::FireChildSpec fc;
    fc.name = "main";
    fc.material = "wood";
    prop_fire.children.push_back(fc);
    setup.fire.prototypes["prop.e4p"] = prop_fire;

    Simulation sim(setup);
    const auto prop = spawn(sim, ObjectKind::Object, "prop.e4p", "prop", {0, 0, 0});
    sim.execute(cmd::SetFireValue{prop, {}, FireValue::Temperature, 1000.0f});
    const auto ff = spawn(sim, ObjectKind::Person, "", "ff", {380, 0, 0});
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireExtinguisher});

    sim.execute(cmd::ExtinguishAction{ff, prop, {}, {}, Agent::WaterSpray, ExtinguishMode::Hand});
    sim.tick();
    const Mover* m = sim.world().mover(ff);
    REQUIRE(m);
    REQUIRE_FALSE(m->actions.empty());
    CHECK(m->actions.front().type == Action::Type::Extinguish);
    CHECK(m->route.empty());
    CHECK(distance_xy(pos(sim, ff), {380, 0, 0}) < 1.0f);
}
