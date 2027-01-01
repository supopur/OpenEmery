// Light switches in the simulation: switch-on times, per-light switches, the lights driving
// switches by itself and the snapshot.

#include "sim_test_maps.hpp"

#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>

using namespace oe;
using namespace oe::sim;

namespace {

ObjectId spawn_car(Simulation& sim, const char* name, Vec3 at, float heading = 0) {
    sim.submit(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", name, at, heading, kNoPlayer});
    sim.tick();
    return sim.world().find_by_name(name);
}

const ObjectLights* in_snapshot(const Snapshot& s, ObjectId id) {
    for (const ObjectLights& o : s.lights) {
        if (o.id == id) {
            return &o;
        }
    }
    return nullptr;
}

bool lit(const LightState& l, model::LightGroup g) {
    return (l.groups() & light_bit(g)) != 0;
}

} // namespace

TEST_CASE("lights: a group starts its pattern when it is switched on") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn_car(sim, "car", {0, 0, 0});
    for (int i = 0; i < 9; ++i) {
        sim.tick();
    }
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.lights.empty());

    sim.submit(cmd::SetLight{car, LightKind::Blue, 1});
    sim.tick();
    const double switched = snap.time; // the tick the command applied in
    sim.tick();
    sim.submit(cmd::SetLight{car, LightKind::Blue, 1}); // already on: the pattern goes on
    sim.submit(cmd::SetLight{car, LightKind::Blinker, 1});
    sim.tick();
    sim.submit(cmd::SetLight{car, LightKind::Blinker, 3}); // hazard lights flash together
    sim.tick();
    sim.write_snapshot(snap);
    const ObjectLights* o = in_snapshot(snap, car);
    REQUIRE(o);
    const auto at = [&](model::LightGroup g) { return o->since[static_cast<std::size_t>(g)]; };
    CHECK(at(model::LightGroup::Blue) == doctest::Approx(switched));
    CHECK(at(model::LightGroup::BlinkerLeft) == at(model::LightGroup::BlinkerRight));
    CHECK(at(model::LightGroup::BlinkerLeft) > at(model::LightGroup::Blue));
    CHECK(o->groups == (light_bit(model::LightGroup::Blue) | light_bit(model::LightGroup::BlinkerLeft) |
                        light_bit(model::LightGroup::BlinkerRight)));
}

TEST_CASE("lights: single lights switch off and on, and go with the object") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn_car(sim, "car", {0, 0, 0});
    sim.submit(cmd::SetLightEnabled{car, 7, false});
    sim.submit(cmd::SetLightEnabled{car, 3, false});
    sim.submit(cmd::SetLightEnabled{car, 7, false});
    sim.tick();
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(in_snapshot(snap, car));
    CHECK(in_snapshot(snap, car)->disabled == std::vector<std::uint32_t>{3, 7});
    sim.submit(cmd::SetLightEnabled{car, 3, true});
    sim.submit(cmd::SetLightEnabled{car, 7, true});
    sim.tick();
    sim.write_snapshot(snap);
    CHECK(snap.lights.empty());
}

TEST_CASE("lights: scenery follows the night clock until a script sets its Head group") {
    Simulation sim(SimSetup{});
    sim.submit(cmd::Spawn{ObjectKind::Object, "lamp.e4p", "lamp", {}, 0, kNoPlayer});
    sim.submit(cmd::SetDayCycle{18 * 3600, 7 * 3600});
    sim.submit(cmd::SetTimeOfDay{23 * 3600});
    sim.tick();
    const auto lamp = sim.world().find_by_name("lamp");
    REQUIRE(lamp);
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.night);
    CHECK_FALSE(in_snapshot(snap, lamp)); // unmanaged: viewer supplies the night default

    sim.submit(cmd::SetLightEnabled{lamp, 7, false});
    sim.tick();
    sim.write_snapshot(snap);
    REQUIRE(in_snapshot(snap, lamp));
    CHECK(in_snapshot(snap, lamp)->groups == light_bit(model::LightGroup::Head));
    CHECK(in_snapshot(snap, lamp)->disabled == std::vector<std::uint32_t>{7});

    sim.submit(cmd::SetLightEnabled{lamp, 7, true});
    sim.submit(cmd::SetLight{lamp, LightKind::Head, 0});
    sim.tick();
    sim.write_snapshot(snap);
    REQUIRE(in_snapshot(snap, lamp)); // an empty override is not an absent override
    CHECK(in_snapshot(snap, lamp)->groups == 0);
    CHECK(in_snapshot(snap, lamp)->disabled.empty());

    sim.submit(cmd::SetTimeOfDay{12 * 3600});
    sim.submit(cmd::SetLight{lamp, LightKind::Head, 1});
    sim.tick();
    sim.write_snapshot(snap);
    REQUIRE(in_snapshot(snap, lamp));
    CHECK_FALSE(snap.night);
    CHECK(in_snapshot(snap, lamp)->groups == light_bit(model::LightGroup::Head));
}

TEST_CASE("lights: a vehicle brakes and blinks by itself while driving") {
    auto map = test::cross_map();
    Simulation sim(map, {});
    const ObjectId car = spawn_car(sim, "car", {-1400, -60, 0});
    REQUIRE(car);
    sim.submit(cmd::MoveTo{car, {0, 1200, 0}}); // east along the first street, then left (north)
    bool left = false, right = false, braked = false, brake_while_accelerating = false;
    float last_speed = 0;
    for (int i = 0; i < 20 * 30; ++i) {
        sim.tick();
        const LightState& l = sim.world().lights(car);
        left = left || lit(l, model::LightGroup::BlinkerLeft);
        right = right || lit(l, model::LightGroup::BlinkerRight);
        braked = braked || lit(l, model::LightGroup::Brake);
        const float speed = sim.world().mover(car)->speed;
        if (i < 5 && speed > last_speed && lit(l, model::LightGroup::Brake)) {
            brake_while_accelerating = true;
        }
        last_speed = speed;
        if (sim.world().mover(car)->actions.empty() && speed == 0) {
            break;
        }
    }
    CHECK(left);
    CHECK_FALSE(right);
    CHECK(braked);
    CHECK_FALSE(brake_while_accelerating);
    for (int i = 0; i < 40; ++i) {
        sim.tick();
    }
    const LightState& parked = sim.world().lights(car);
    CHECK_FALSE(lit(parked, model::LightGroup::Brake));
    CHECK_FALSE(lit(parked, model::LightGroup::BlinkerLeft));
}

TEST_CASE("lights: scripted switches and automatic ones are independent") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn_car(sim, "car", {0, 0, 0});
    sim.submit(cmd::SetLight{car, LightKind::Brake, 1});
    sim.tick();
    sim.tick();
    CHECK(lit(sim.world().lights(car), model::LightGroup::Brake));
    sim.submit(cmd::SetLight{car, LightKind::TrafficLight, 2});
    sim.tick();
    CHECK(lit(sim.world().lights(car), model::LightGroup::TrafficYellow));
}

TEST_CASE("lights: headlights come on at night for vehicles with somebody on board") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn_car(sim, "car", {0, 0, 0});
    const ObjectId empty = spawn_car(sim, "empty", {2000, 0, 0});
    sim.submit(cmd::SetMaxPassengers{car, 2});
    sim.submit(cmd::Spawn{ObjectKind::Person, "man.e4p", "man", {0, 300, 0}, 0, kNoPlayer});
    sim.tick();
    sim.execute(cmd::AddPassenger{car, sim.world().find_by_name("man")});
    sim.submit(cmd::SetTimeOfDay{23 * 3600});
    sim.tick();
    CHECK_FALSE(lit(sim.world().lights(car), model::LightGroup::Head)); // no day cycle, no night

    sim.submit(cmd::SetDayCycle{18 * 3600, 7 * 3600});
    sim.tick();
    CHECK(lit(sim.world().lights(car), model::LightGroup::Head));
    CHECK_FALSE(lit(sim.world().lights(empty), model::LightGroup::Head));
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.night);
    CHECK(snap.time_of_day == doctest::Approx(23 * 3600).epsilon(0.001));

    sim.submit(cmd::SetTimeOfDay{12 * 3600});
    sim.tick();
    CHECK_FALSE(lit(sim.world().lights(car), model::LightGroup::Head));
}

TEST_CASE("lights: a script can enable headlights for the evening while blue lights flash all day") {
    Simulation sim(SimSetup{});
    const auto car = spawn_car(sim, "engine", {});
    sim.execute(cmd::SetDayCycle{18 * 3600, 7 * 3600});
    sim.execute(cmd::SetLight{car, LightKind::Blue, 1});
    sim.execute(cmd::SetLight{car, LightKind::Head, 1});
    Snapshot snapshot;
    const auto check = [&](int hour, bool head) {
        sim.execute(cmd::SetTimeOfDay{static_cast<float>(hour * 3600)});
        sim.write_snapshot(snapshot);
        const auto* lights = in_snapshot(snapshot, car);
        REQUIRE(lights);
        CHECK((lights->groups & light_bit(model::LightGroup::Blue)) != 0);
        CHECK(((lights->groups & light_bit(model::LightGroup::Head)) != 0) == head);
    };
    check(12, false);
    check(19, false);
    check(20, true);
    check(7, true);
    check(9, false);
    sim.execute(cmd::SetLight{car, LightKind::Head, 0});
    check(22, false);
}

TEST_CASE("lights: sidecar groups, beacons and sync are switches the snapshot carries") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn_car(sim, "car", {0, 0, 0});
    Snapshot snap;

    sim.submit(cmd::SetLightGroup{car, "ta_left", true});
    sim.submit(cmd::SetLightGroup{car, "stage2", true});
    sim.submit(cmd::SetLightGroup{car, "stage2", true}); // already on
    sim.submit(cmd::SetLightSync{car, false});
    sim.tick();
    sim.write_snapshot(snap);
    const ObjectLights* o = in_snapshot(snap, car);
    REQUIRE(o);
    CHECK(o->on_groups == std::vector<std::string>{"stage2", "ta_left"});
    CHECK(o->sync == 1);
    CHECK(o->groups == 0); // the legacy switches are untouched

    sim.submit(cmd::SetBeacon{car, "roof", BeaconOp::Sweep, 40, -40});
    sim.submit(cmd::SetBeacon{car, "", BeaconOp::Speed, 90, 0});
    sim.tick();
    const double now = snap.time + sim.dt();
    sim.submit(cmd::SetBeacon{car, "roof", BeaconOp::Freeze, 0, 0});
    sim.tick();
    sim.write_snapshot(snap);
    o = in_snapshot(snap, car);
    REQUIRE(o);
    REQUIRE(o->beacons.size() == 2);
    CHECK(o->beacons[0].beacon.empty());
    CHECK(o->beacons[0].has_rpm);
    CHECK_FALSE(o->beacons[0].has_sweep);
    CHECK(o->beacons[1].beacon == "roof");
    CHECK(o->beacons[1].rpm == 90);
    CHECK(o->beacons[1].sweep_min == -40);
    CHECK(o->beacons[1].sweep_max == 40);
    CHECK(o->beacons[1].frozen);
    CHECK(o->beacons[1].frozen_at == doctest::Approx(now + sim.dt()).epsilon(0.05));

    sim.submit(cmd::SetBeacon{car, "", BeaconOp::Angle, 500, 0}); // every beacon, clamped
    sim.tick();
    sim.write_snapshot(snap);
    o = in_snapshot(snap, car);
    REQUIRE(o->beacons.size() == 2);
    CHECK(o->beacons[1].has_angle);
    CHECK(o->beacons[1].angle == 360);
    CHECK_FALSE(o->beacons[1].frozen);

    sim.submit(cmd::SetBeacon{car, "", BeaconOp::Reset, 0, 0});
    sim.submit(cmd::SetLightGroup{car, "", false});
    sim.tick();
    sim.write_snapshot(snap);
    o = in_snapshot(snap, car);
    REQUIRE(o); // sync is still set
    CHECK(o->beacons.empty());
    CHECK(o->on_groups.empty());

    // Limits and a player's command are refused.
    for (int i = 0; i < 40; ++i) {
        sim.submit(cmd::SetLightGroup{car, "g" + std::to_string(i), true});
        sim.submit(cmd::SetBeacon{car, "b" + std::to_string(i), BeaconOp::Speed, 1, 0});
    }
    sim.submit(CommandMessage{PlayerId{1}, cmd::SetLightSync{car, true}});
    sim.tick();
    sim.write_snapshot(snap);
    o = in_snapshot(snap, car);
    REQUIRE(o);
    CHECK(o->on_groups.size() == kMaxGroupsOn);
    CHECK(o->beacons.size() == kMaxBeaconControls);
    CHECK(o->sync == 1);
}

TEST_CASE("lights: players can switch blue lights only on vehicles they control") {
    SimSetup setup;
    setup.policy = ControlPolicy::Owner;
    Simulation sim(std::move(setup));
    const PlayerId owner{1};
    sim.submit(cmd::Spawn{ObjectKind::Vehicle, "car", "rescue", {}, 0, owner});
    sim.tick();
    const auto car = sim.world().find_by_name("rescue");
    REQUIRE(car);
    sim.submit(cmd::SetCommandable{car, true});
    const cmd::SetLight blue{car, LightKind::Blue, 1};
    sim.submit(CommandMessage{PlayerId{2}, blue});
    sim.tick();
    CHECK_FALSE(lit(sim.world().lights(car), model::LightGroup::Blue));
    sim.submit(CommandMessage{owner, blue});
    sim.submit(CommandMessage{owner, cmd::SetLight{car, LightKind::Head, 1}});
    sim.tick();
    CHECK(lit(sim.world().lights(car), model::LightGroup::Blue));
    CHECK_FALSE(lit(sim.world().lights(car), model::LightGroup::Head));
}

TEST_CASE("lights: ReturnToBase turns blue lights off when it starts") {
    Simulation sim(SimSetup{});
    const ObjectId car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "rescue", {}, 0, kHostPlayer});
    sim.execute(cmd::SetLight{car, LightKind::Blue, 1});
    CHECK(lit(sim.world().lights(car), model::LightGroup::Blue));
    sim.execute(cmd::Wait{car, 0.1f});
    sim.execute(cmd::ReturnToBase{car, ActionInsert::Append});
    sim.tick();
    // Wait is still running; ReturnToBase has not started yet.
    CHECK(lit(sim.world().lights(car), model::LightGroup::Blue));
    for (int i = 0; i < 4; ++i) sim.tick();
    CHECK_FALSE(lit(sim.world().lights(car), model::LightGroup::Blue));
}
