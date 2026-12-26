// Pursuits (pursuit.cpp) on synthetic roads.
#include <doctest/doctest.h>

#include "sim_test_maps.hpp"

#include "oe/sim/simulation.hpp"

#include <cmath>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

// A square block of streets with a way off each corner.
model::Map block_map() {
    model::Map m = test::flat_map();
    test::add_street(m, {{-1900, -1200, 0}, {1900, -1200, 0}}, 150, "south");
    test::add_street(m, {{-1900, 1200, 0}, {1900, 1200, 0}}, 150, "north");
    test::add_street(m, {{-1200, -1900, 0}, {-1200, 1900, 0}}, 150, "west");
    test::add_street(m, {{1200, -1900, 0}, {1200, 1900, 0}}, 150, "east");
    return m;
}

ObjectId add_car(Simulation& s, Vec3 at, float speed) {
    const ObjectId id = s.world().next_id();
    s.submit(cmd::Spawn{ObjectKind::Vehicle, "car", "car", at, 0, kNoPlayer});
    s.tick();
    s.submit(cmd::SetMaxSpeed{id, speed});
    s.tick();
    return id;
}

// Parked cars round a 240 x 110 car at (0, -1200) facing +x, the police behind it at x -280:
// one ahead and two on each side, so there is no gap to turn out through.
void box_in(Simulation& s) {
    add_car(s, {280, -1200, 0}, 500);
    for (const float x : {0.0f, 250.0f}) {
        add_car(s, {x, -1030, 0}, 500);
        add_car(s, {x, -1370, 0}, 500);
    }
}

float apart(const Simulation& s, ObjectId a, ObjectId b) {
    const Vec3 p = s.world().position(s.world().slot(a)), q = s.world().position(s.world().slot(b));
    return std::hypot(p.x - q.x, p.y - q.y);
}

} // namespace

TEST_CASE("sim pursuit: cars follow a moving one in a line and stop behind it when it stops") {
    Simulation s(block_map(), {});
    const ObjectId quarry = add_car(s, {-700, -1200, 0}, 400);
    const ObjectId first = add_car(s, {-1200, -1200, 0}, 600);
    const ObjectId second = add_car(s, {-1700, -1200, 0}, 600);
    s.submit(cmd::MoveTo{quarry, {1200, 1200, 0}});
    s.submit(cmd::Pursue{first, quarry});
    s.submit(cmd::Pursue{second, quarry});
    float closest = 1e9f;
    for (int i = 0; i < 20 * 30; ++i) {
        s.tick();
        closest = std::min(closest, apart(s, first, second));
    }
    CHECK(closest > 100); // never inside each other
    CHECK(apart(s, first, quarry) < 800);
    CHECK(apart(s, second, quarry) < 1800);
    CHECK(s.world().mover(first)->actions.empty());
    CHECK(s.world().mover(second)->actions.empty());
}

TEST_CASE("sim pursuit: a getaway runs on past two minutes: the chase alone never stops it") {
    // Until 2026-12-21 it gave itself up after two minutes once pursuers had been close for a
    // while, and stopped in open road (it should not).
    Simulation s(block_map(), {});
    const ObjectId getaway = add_car(s, {0, -1200, 0}, 500);
    s.submit(cmd::SetVehicleRole{getaway, 28});
    const ObjectId police = add_car(s, {-600, -1200, 0}, 600);
    s.submit(cmd::Pursue{police, getaway});
    float moved_late = 0;
    Vec3 last = s.world().position(s.world().slot(getaway));
    for (int tick = 0; tick < 20 * 160; ++tick) {
        s.tick();
        const Vec3 p = s.world().position(s.world().slot(getaway));
        if (tick >= 20 * 130) {
            moved_late += std::hypot(p.x - last.x, p.y - last.y);
        }
        last = p;
    }
    CHECK_FALSE(s.world().mover(getaway)->gave_up);
    CHECK(moved_late > 3000); // still driving between 130 s and 160 s
}

TEST_CASE("sim pursuit: people out of a getaway run on while a unit is near, and the officer runs them down") {
    // Until 2026-12-21 they ran one stretch and stood; the arresting officer walked after them and
    // gave up after four tries, about 5 s.
    SimSetup setup;
    model::UnitPrototype cop;
    cop.person = model::PersonPrototype{};
    cop.person->role = 2;
    cop.person->squad_type = 11;
    cop.type = 11;
    setup.units["cop.e4p"] = cop;
    auto map = block_map();
    map.terrain.spacing = 240;
    map.terrain.origin = {-7680, -7680};
    Simulation s(map, setup);
    const ObjectId getaway = add_car(s, {0, -1200, 0}, 500);
    const ObjectId police = add_car(s, {-280, -1200, 0}, 600);
    box_in(s);
    s.submit(cmd::SetVehicleRole{getaway, 28});
    const ObjectId crook = s.world().next_id();
    s.submit(cmd::Spawn{ObjectKind::Person, "man", "man", {0, -1100, 0}, 0, kNoPlayer});
    s.tick();
    s.submit(cmd::AddPassenger{getaway, crook});
    s.submit(cmd::Pursue{police, getaway});
    for (int i = 0; i < 20 * 30 && !s.world().mover(getaway)->gave_up; ++i) {
        s.tick();
    }
    REQUIRE(s.world().mover(getaway)->gave_up);
    for (int i = 0; i < 20 * 2; ++i) {
        s.tick();
    }
    REQUIRE_FALSE(s.world().mover(crook)->vehicle);
    // An officer of the player's arrives on foot and goes to arrest it.
    const Vec3 at = s.world().position(s.world().slot(crook));
    const ObjectId officer = s.world().next_id();
    Vec3 start = at + Vec3{-400, 0, 0};
    bool long_chase = false;
    SUBCASE("intercept from the side") {}
    SUBCASE("follow from behind through the end of the first flight") {
        // Stay inside the 1500-unit notice radius, with enough of a head
        // start to observe continued flight before the faster officer arrives.
        const auto from_car = at - s.world().position(s.world().slot(getaway));
        const auto distance = std::hypot(from_car.x, from_car.y);
        REQUIRE(distance > 0);
        start = at - from_car * (1000.f / distance);
        start.z = s.ground_height(start.x, start.y);
        long_chase = true;
    }
    s.submit(cmd::Spawn{ObjectKind::Person, "cop.e4p", "", start, 0, PlayerId{1}});
    s.tick();
    s.submit(cmd::Arrest{officer, crook, false, ActionInsert::NewList});
    float ran_late = 0, travelled = 0;
    Vec3 last = s.world().position(s.world().slot(crook));
    int tick = 0;
    for (; tick < 20 * 90 && !s.persons().find(crook)->led_by; ++tick) {
        s.tick();
        const Vec3 p = s.world().position(s.world().slot(crook));
        const auto step = std::hypot(p.x - last.x, p.y - last.y);
        travelled += step;
        if (tick >= 20 * 10 && tick < 20 * 15) {
            ran_late += step;
        }
        last = p;
        if (!s.persons().find(crook)->led_by) {
            REQUIRE_FALSE(s.world().mover(officer)->actions.empty()); // the officer never gives up
        }
    }
    CAPTURE(tick);
    if (long_chase) {
        CHECK(tick > 20 * 15);
        CHECK(travelled > 4000); // continued beyond the original flight range
        CHECK(ran_late > 500); // still running 10 to 15 s after the officer set off
    } else {
        CHECK(tick < 20 * 15);
        CHECK(std::hypot(last.x - at.x, last.y - at.y) > 500);
    }
    CHECK(s.persons().find(crook)->led_by == officer); // caught in the end
}

TEST_CASE("sim pursuit: a scripted escape can manoeuvre past a parked car before pursuit") {
    // Give the parked cars room on both sides of the street.
    auto map = block_map();
    map.terrain.spacing = 160;
    map.terrain.origin = {-5120, -5120};
    Simulation s(map, {});
    const ObjectId getaway = add_car(s, {-800, -1200, 0}, 500);
    const ObjectId parked = add_car(s, {-300, -1200, 0}, 500);
    s.submit(cmd::SetVehicleRole{getaway, 28});
    s.submit(cmd::Escape{getaway, 30});
    float closest = apart(s, getaway, parked);
    float farthest = 0;
    for (int tick = 0; tick < 20 * 20; ++tick) {
        s.tick();
        closest = std::min(closest, apart(s, getaway, parked));
        const Vec3 p = s.world().position(s.world().slot(getaway));
        farthest = std::max(farthest, std::hypot(p.x + 800, p.y + 1200));
    }
    CHECK(closest > 100);
    CHECK(farthest > 1500);
}

TEST_CASE("sim pursuit: a branching dead end is avoided and an escape inside it heads back out") {
    auto map = block_map();
    map.terrain.spacing = 240;
    map.terrain.origin = {-7680, -7680};
    test::add_street(map, {{1900, -1200, 0}, {3000, -1200, 0}, {4300, -1200, 0}}, 150);
    test::add_street(map, {{3000, -1200, 0}, {3000, -200, 0}}, 150);
    Simulation s(map, {});
    float start = 0;
    SUBCASE("on the circuit") {}
    SUBCASE("facing the blind end inside the branch") {
        start = 3700;
    }
    const ObjectId car = add_car(s, {start, -1200, 0}, 500);
    s.submit(cmd::SetVehicleRole{car, 28});
    s.submit(cmd::Escape{car, 30});
    s.tick();
    const auto& route = s.world().mover(car)->route;
    REQUIRE(route.size() >= 5);
    for (std::size_t i = 1; i < route.size(); ++i) {
        if (start > 0 && route[i].position.x > 1200) {
            CHECK(route[i].position.x < route[i - 1].position.x);
            CHECK(route[i].position.y == -1200);
        } else {
            CHECK(std::abs(route[i].position.x) <= 1200);
            CHECK(std::abs(route[i].position.y) <= 1200);
        }
    }
    CHECK(route.back().position.x <= 1200);
}

TEST_CASE("sim pursuit: a getaway crosses a knot of join links as one junction and never turns back in it") {
    // As at a KH crossing (2026-12-21): a side street crosses a dead-end street at a slant and ends
    // 40 past it, so its end is joined back to the street and three links close a small triangle.
    // The escape ranks took the triangle for a circuit, which outranked the street ahead: a car
    // that came that way went round it and drove back where it came from.
    auto map = block_map();
    map.terrain.spacing = 240;
    map.terrain.origin = {-7680, -7680};
    test::add_street(map, {{-1200, 0, 0}, {-5000, 0, 0}}, 150, "dead end");
    test::add_street(map, {{-6500, 3500, 0}, {-2960, -40, 0}}, 8, "slanted");
    int entered = 0;
    for (std::uint32_t seed = 1; seed <= 8; ++seed) {
        SimSetup setup;
        setup.seed = seed;
        Simulation s(map, setup);
        const ObjectId id = s.world().next_id();
        s.submit(cmd::Spawn{ObjectKind::Vehicle, "car", "car", {-1200, -600, 0}, 1.5708f, kNoPlayer});
        s.tick();
        s.submit(cmd::SetMaxSpeed{id, 500});
        s.submit(cmd::SetVehicleRole{id, 28});
        s.submit(cmd::Escape{id, 60});
        // At the knot from the east, it must reach the far side of it (x below -3400) before it
        // is ever back east of -2400.
        bool at_knot = false;
        for (int i = 0; i < 20 * 60; ++i) {
            s.tick();
            const Vec3 p = s.world().position(s.world().slot(id));
            if (!at_knot && std::abs(p.x + 2980) < 120 && std::abs(p.y) < 150) {
                at_knot = true;
                ++entered;
            }
            if (at_knot && p.x < -3400) {
                at_knot = false;
            }
            if (at_knot && p.x > -2400) {
                FAIL("seed " << seed << ": turned back at the knot, tick " << i);
            }
        }
    }
    // With the knot ranked honestly (the street is a dead end past it), the getaway keeps to the
    // block and never goes in.
    CHECK(entered == 0);
}

TEST_CASE("sim pursuit: escape varies between through streets and replays with the same seed") {
    auto map = block_map();
    test::add_street(map, {{-1200, 0, 0}, {1200, 0, 0}}, 150, "middle");
    const auto turn = [&](std::uint32_t seed) {
        SimSetup setup;
        setup.seed = seed;
        Simulation s(map, setup);
        const ObjectId car = add_car(s, {0, 0, 0}, 500);
        s.submit(cmd::SetVehicleRole{car, 28});
        s.submit(cmd::Escape{car, 30});
        s.tick();
        const auto& route = s.world().mover(car)->route;
        REQUIRE(route.size() >= 3);
        return route[2].position.y;
    };
    bool north = false, south = false;
    for (std::uint32_t seed = 1; seed <= 12; ++seed) {
        const float y = turn(seed);
        CHECK(turn(seed) == y);
        north = north || y > 0;
        south = south || y < 0;
    }
    CHECK(north);
    CHECK(south);
}

TEST_CASE("sim pursuit: occupants flee immediately when police pin the car early") {
    Simulation s(block_map(), {});
    const ObjectId getaway = add_car(s, {0, -1200, 0}, 500);
    const ObjectId police = add_car(s, {-280, -1200, 0}, 600);
    box_in(s);
    s.submit(cmd::SetVehicleRole{getaway, 28});
    const ObjectId passenger = s.world().next_id();
    s.submit(cmd::Spawn{ObjectKind::Person, "man", "man", {0, -1100, 0}, 0, kNoPlayer});
    s.tick();
    s.submit(cmd::AddPassenger{getaway, passenger});
    s.submit(cmd::Pursue{police, getaway});
    for (int i = 0; i < 20 * 30 && !s.world().mover(getaway)->gave_up; ++i) {
        s.tick();
    }
    const auto& car = *s.world().mover(getaway);
    CAPTURE(car.blocked_time);
    CAPTURE(car.stall_time);
    CAPTURE(car.chase_time);
    REQUIRE(car.gave_up);
    CHECK(car.chase_time >= 6);
    CHECK(car.chase_time < 120);
    CHECK(car.bail_time == 0);
    REQUIRE(s.persons().find(passenger));
    CHECK(s.persons().find(passenger)->fleeing);
    for (int tick = 0; tick < 20 * 5; ++tick) {
        s.tick();
    }
    CHECK_FALSE(s.world().mover(passenger)->vehicle);
    CHECK(apart(s, passenger, getaway) > 300);
}

TEST_CASE("sim pursuit: fleeing vehicle swerves around stopped traffic and police units") {
    Simulation s(block_map(), {});
    const ObjectId getaway = add_car(s, {0, -1200, 0}, 500);
    // Block the right lane ahead with a stopped civilian car and a player police unit.
    const ObjectId traffic = add_car(s, {450, -1140, 0}, 500);
    const ObjectId unit = s.world().next_id();
    s.submit(cmd::Spawn{ObjectKind::Vehicle, "patrol", "patrol", {850, -1140, 0}, 0, PlayerId{1}});
    s.submit(cmd::SetVehicleRole{getaway, 28});
    s.tick();
    REQUIRE(s.world().mover(traffic));
    REQUIRE(s.world().mover(unit));

    s.submit(cmd::Escape{getaway, 15.0f});

    for (int i = 0; i < 20 * 10; ++i) {
        s.tick();
    }
    const auto& car = *s.world().mover(getaway);
    CHECK(distance_xy(s.world().position(car.slot), {0, -1200, 0}) > 1400.0f);
    CHECK(apart(s, getaway, traffic) > 250.0f);
    CHECK(apart(s, getaway, unit) > 250.0f);
    CHECK(car.stall_time < 2.0f);
}

TEST_CASE("sim pursuit: bail_out stops the vehicle and keeps occupants fleeing across LeaveVehicle") {
    Simulation s(block_map(), {});
    const ObjectId getaway = add_car(s, {0, -1200, 0}, 500);
    const ObjectId police = add_car(s, {-280, -1200, 0}, 600);
    box_in(s);
    s.submit(cmd::SetVehicleRole{getaway, 28});
    const ObjectId driver = s.world().next_id();
    s.submit(cmd::Spawn{ObjectKind::Person, "man", "man", {0, -1100, 0}, 0, kNoPlayer});
    s.tick();
    s.submit(cmd::AddPassenger{getaway, driver});
    s.submit(cmd::Pursue{police, getaway});

    for (int i = 0; i < 20 * 30 && !s.world().mover(getaway)->gave_up; ++i) {
        s.tick();
    }
    const Vec3 stopped_at = s.world().position(s.world().mover(getaway)->slot);
    for (int i = 0; i < 20 * 5; ++i) {
        s.tick();
    }
    const auto& car = *s.world().mover(getaway);
    CHECK(car.speed == 0.0f);
    CHECK(car.actions.empty());
    CHECK(distance_xy(s.world().position(car.slot), stopped_at) < 5.0f);
    CHECK_FALSE(s.world().mover(driver)->vehicle);
    CHECK(apart(s, driver, getaway) > 300.0f);
}

TEST_CASE("sim pursuit: SetFleeing while exiting a vehicle makes the occupant flee on exit") {
    Simulation s(block_map(), {});
    const ObjectId getaway = add_car(s, {0, -1200, 0}, 500);
    const ObjectId passenger = s.world().next_id();
    s.submit(cmd::Spawn{ObjectKind::Person, "thief", "thief", {0, -1100, 0}, 0, kNoPlayer});
    s.tick();
    s.submit(cmd::AddPassenger{getaway, passenger});
    s.tick();
    REQUIRE(s.world().mover(passenger)->vehicle == getaway);

    // Mirrors FOXChase: queue LeaveVehicle and immediately call SetFleeing(true) while still inside.
    s.submit(cmd::LeaveVehicle{passenger, ActionInsert::NewList});
    s.submit(cmd::SetPersonBehaviour{passenger, cmd::BehaviourSetting::Fleeing, 0.0f, true, {}});
    for (int i = 0; i < 20 * 6; ++i) {
        s.tick();
    }
    CHECK_FALSE(s.world().mover(passenger)->vehicle);
    CHECK(apart(s, passenger, getaway) > 300.0f);
}

TEST_CASE("sim pursuit: fleeing vehicle brakes for sharp corners and does not stall on bends") {
    Simulation s(block_map(), {});
    const ObjectId getaway = add_car(s, {200, -1200, 0}, 700);
    s.submit(cmd::SetVehicleRole{getaway, 28});
    s.submit(cmd::Escape{getaway, 25.0f});

    float max_off_road = 0.0f;
    float max_stall = 0.0f;
    for (int i = 0; i < 20 * 20; ++i) {
        s.tick();
        const auto& car = *s.world().mover(getaway);
        const Vec3 p = s.world().position(car.slot);
        // Nearest distance to the square road loop (x = +-1200 or y = +-1200).
        const float dx = std::min(std::abs(p.x - 1200.0f), std::abs(p.x + 1200.0f));
        const float dy = std::min(std::abs(p.y - 1200.0f), std::abs(p.y + 1200.0f));
        max_off_road = std::max(max_off_road, std::min(dx, dy));
        max_stall = std::max(max_stall, car.stall_time);
    }
    CHECK(max_off_road < 260.0f);
    CHECK(max_stall < 2.0f);
}

TEST_CASE("sim pursuit: recovering an installed strip requires free hands") {
    Simulation s(block_map(), {});
    const Vec3 at{-1035, -400, 0};
    const auto officer = s.world().next_id();
    s.execute(cmd::Spawn{ObjectKind::Person, "", "officer", at, 0, PlayerId{1}});
    s.execute(cmd::SetEquipment{officer, model::kEquipRoadblock});
    const auto strip = s.world().next_id();
    cmd::UseEquipment place;
    place.person = officer;
    place.point = at;
    place.seconds = 0.1f;
    s.execute(place);
    for (int i = 0; i < 10; ++i) s.tick();
    REQUIRE(s.is_roadblock(strip));
    CHECK(s.equipment(officer) == 0);

    cmd::PushOrder pickup;
    pickup.object = officer;
    pickup.kind = OrderKind::PickUp;
    pickup.target = strip;
    s.execute(cmd::SetEquipment{officer, model::kEquipFireAxe});
    s.execute(pickup);
    for (int i = 0; i < 10; ++i) s.tick();
    CHECK(s.world().mover(officer)->actions.empty());
    CHECK(s.is_roadblock(strip));
    CHECK(s.equipment(officer) == model::kEquipFireAxe);
    s.execute(cmd::SetEquipment{officer, 0});
    s.execute(pickup);
    for (int i = 0; i < 10; ++i) s.tick();
    CHECK_FALSE(s.world().exists(strip));
    CHECK(s.equipment(officer) == model::kEquipRoadblock);
}

TEST_CASE("sim pursuit: spikestrip stops a chased getaway and civilian-type cars with gangsters bail out") {
    Simulation s(block_map(), {});
    // The getaway turns from east into the northbound lane, passing x = -1035 at the strip.
    bool crosses = true;
    SUBCASE("drive straight across the strip") {}
    SUBCASE("pass beside the end of the strip") { crosses = false; }
    const Vec3 strip{crosses ? -1035.f : -1200.f, -400, 0};
    // Officer places a roadblock ahead of a chased car that has a gangster inside (without VT_GANGSTER_GETAWAY).
    const ObjectId cop = s.world().next_id();
    s.execute(cmd::Spawn{ObjectKind::Person, "", "cop", strip, kPi / 2, PlayerId{1}});
    s.execute(cmd::SetEquipment{cop, oe::model::kEquipRoadblock});
    cmd::UseEquipment place;
    place.person = cop;
    place.point = strip;
    place.seconds = 0.1f;
    s.execute(place);
    for (int i = 0; i < 10; ++i) s.tick();
    CHECK(s.has_roadblock());
    CHECK(s.world().mover(cop)->equipment == 0);

    s.submit(cmd::MoveTo{cop, {-600, -400, 0}});
    for (int i = 0; i < 80; ++i) s.tick();
    const ObjectId car = add_car(s, {-1200, -800, 0}, 500);
    const ObjectId gangster = s.world().next_id();
    s.execute(cmd::Spawn{ObjectKind::Person, "", "gangster", {-1200, -800, 0}, 0, kNoPlayer});
    s.execute(cmd::SetPersonValue{gangster, PersonValue::Role, static_cast<float>(PersonRole::Gangster)});
    s.execute(cmd::EnterVehicle{gangster, car});
    for (int i = 0; i < 5; ++i) s.tick();
    REQUIRE(s.world().mover(gangster)->vehicle == car);

    const ObjectId police = add_car(s, {-1200, -1200, 0}, 700);
    s.execute(cmd::SetOwner{police, PlayerId{1}});
    s.submit(cmd::Pursue{police, car});
    for (int i = 0; i < 200 && !s.world().mover(car)->gave_up; ++i) {
        s.tick();
    }
    if (!crosses) {
        CHECK_FALSE(s.world().mover(car)->gave_up);
        CHECK(s.world().mover(gangster)->vehicle == car);
        return;
    }
    CHECK(s.world().mover(car)->gave_up);
    for (int i = 0; i < 10; ++i) s.tick();
    CHECK_FALSE(s.world().mover(gangster)->vehicle);
    CHECK(s.persons().find(gangster)->fleeing);
}
