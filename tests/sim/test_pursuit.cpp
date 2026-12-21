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

TEST_CASE("sim pursuit: a getaway runs for two minutes, and once cornered its people run") {
    Simulation s(block_map(), {});
    const ObjectId getaway = add_car(s, {0, -1200, 0}, 500);
    s.submit(cmd::SetVehicleRole{getaway, 28});
    const ObjectId gangster = s.world().next_id();
    s.submit(cmd::Spawn{ObjectKind::Person, "man", "man", {0, -1100, 0}, 0, kNoPlayer});
    s.tick();
    s.submit(cmd::AddPassenger{getaway, gangster});
    const ObjectId police = add_car(s, {-600, -1200, 0}, 600);
    s.submit(cmd::Pursue{police, getaway});
    float farthest = 0;
    const Vec3 start = s.world().position(s.world().slot(getaway));
    int ticks = 0;
    for (; ticks < 20 * 300 && !s.world().mover(getaway)->gave_up; ++ticks) {
        s.tick();
        const Vec3 p = s.world().position(s.world().slot(getaway));
        farthest = std::max(farthest, std::hypot(p.x - start.x, p.y - start.y));
    }
    CHECK(farthest > 1000);  // it ran
    CHECK(ticks >= 20 * 120); // and nothing stopped it early
    CHECK(s.world().mover(getaway)->gave_up);
    for (int i = 0; i < 20 * 10; ++i) {
        s.tick();
    }
    CHECK(s.world().mover(getaway)->passengers.empty());
    CHECK_FALSE(s.world().mover(gangster)->vehicle);
    CHECK(apart(s, gangster, getaway) > 300);
    CHECK(s.world().mover(police)->actions.empty());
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
    const ObjectId police = add_car(s, {-300, -1200, 0}, 600);
    add_car(s, {300, -1200, 0}, 500);
    add_car(s, {0, -900, 0}, 500);
    add_car(s, {0, -1500, 0}, 500);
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
    const ObjectId police = add_car(s, {-300, -1200, 0}, 600);
    add_car(s, {300, -1200, 0}, 500);
    add_car(s, {0, -900, 0}, 500);
    add_car(s, {0, -1500, 0}, 500);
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
