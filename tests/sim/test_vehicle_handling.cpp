// How one vehicle drives, as a script sets it (vehicle_handling.cpp, docs/sim.md "Vehicle
// handling"): defaults, limits, reset, the effect on driving and the reads.
#include <doctest/doctest.h>

#include "sim_test_maps.hpp"

#include "oe/sim/simulation.hpp"

#include <cmath>
#include <limits>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup handling_setup() {
    SimSetup setup;
    setup.vehicle_sizes["slow"] = {240, 110};
    setup.vehicle_sizes["fast"] = {240, 110};
    setup.units["fast"].speed = 200; // about 1235 units/s
    return setup;
}

ObjectId spawn_vehicle(Simulation& sim, const char* prototype, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, prototype, prototype, at, 0, kNoPlayer});
    return id;
}

float value(const Simulation& sim, ObjectId id, HandlingValue what) {
    return sim.handling_value(id, what);
}

} // namespace

TEST_CASE("vehicle handling: an untouched vehicle has the defaults of its prototype") {
    Simulation sim{handling_setup()};
    const ObjectId slow = spawn_vehicle(sim, "slow", {0, 0, 0});
    const ObjectId fast = spawn_vehicle(sim, "fast", {0, 1000, 0});
    CHECK(value(sim, slow, HandlingValue::Acceleration) == doctest::Approx(220));
    CHECK(value(sim, fast, HandlingValue::Acceleration) > 600);
    CHECK(value(sim, slow, HandlingValue::Braking) == doctest::Approx(500));
    CHECK(value(sim, slow, HandlingValue::TurningRadius) == doctest::Approx(180));
    CHECK(value(sim, slow, HandlingValue::CornerGrip) == doctest::Approx(450));
    CHECK(value(sim, slow, HandlingValue::ResponseApproach) == doctest::Approx(2500));
    CHECK(value(sim, slow, HandlingValue::ResponseYield) == 1);
    CHECK_FALSE(sim.vehicle_blocked(slow));
    CHECK_FALSE(sim.vehicle_blocker(slow));
    CHECK(sim.vehicle_destination(slow).x == 0);
    CHECK(value(sim, ObjectId{9999}, HandlingValue::Braking) == 0);
}

TEST_CASE("vehicle handling: values are kept in range, bad ones refused, zero and reset give the default back") {
    Simulation sim{handling_setup()};
    const ObjectId car = spawn_vehicle(sim, "slow", {0, 0, 0});
    const auto set = [&](HandlingValue what, float v) { sim.execute(cmd::SetVehicleHandling{car, what, v}); };
    set(HandlingValue::Braking, 900);
    CHECK(value(sim, car, HandlingValue::Braking) == doctest::Approx(900));
    set(HandlingValue::Braking, -5);
    set(HandlingValue::Braking, std::numeric_limits<float>::quiet_NaN());
    CHECK(value(sim, car, HandlingValue::Braking) == doctest::Approx(900));
    set(HandlingValue::TurningRadius, 10);
    CHECK(value(sim, car, HandlingValue::TurningRadius) == doctest::Approx(120));
    set(HandlingValue::TurningRadius, 100000);
    CHECK(value(sim, car, HandlingValue::TurningRadius) == doctest::Approx(1500));
    set(HandlingValue::CornerGrip, 800);
    set(HandlingValue::ResponseApproach, 0);
    set(HandlingValue::ResponseYield, 0);
    CHECK(value(sim, car, HandlingValue::CornerGrip) == doctest::Approx(800));
    CHECK(value(sim, car, HandlingValue::ResponseApproach) == 0);
    CHECK(value(sim, car, HandlingValue::ResponseYield) == 0);
    set(HandlingValue::Braking, 0);
    CHECK(value(sim, car, HandlingValue::Braking) == doctest::Approx(500));
    set(HandlingValue::All, 0);
    CHECK(value(sim, car, HandlingValue::TurningRadius) == doctest::Approx(180));
    CHECK(value(sim, car, HandlingValue::CornerGrip) == doctest::Approx(450));
    CHECK(value(sim, car, HandlingValue::ResponseApproach) == doctest::Approx(2500));
    CHECK(value(sim, car, HandlingValue::ResponseYield) == 1);
}

TEST_CASE("vehicle handling: a set value survives ChangePrototype and defaults follow the new prototype") {
    Simulation sim{handling_setup()};
    const ObjectId car = spawn_vehicle(sim, "slow", {0, 0, 0});
    sim.execute(cmd::SetVehicleHandling{car, HandlingValue::Braking, 900});
    sim.execute(cmd::ChangePrototype{car, "fast"});
    CHECK(value(sim, car, HandlingValue::Braking) == doctest::Approx(900));
    CHECK(value(sim, car, HandlingValue::Acceleration) > 600);
    sim.execute(cmd::SetVehicleHandling{car, HandlingValue::Acceleration, 100});
    sim.execute(cmd::ChangePrototype{car, "slow"});
    CHECK(value(sim, car, HandlingValue::Acceleration) == doctest::Approx(100));
}

TEST_CASE("vehicle handling: acceleration changes how fast a vehicle gets going") {
    model::Map map = test::flat_map();
    test::add_street(map, {{-1900, -1000, 0}, {1900, -1000, 0}}, 150, "south");
    test::add_street(map, {{-1900, 1000, 0}, {1900, 1000, 0}}, 150, "north");
    Simulation sim(map, handling_setup());
    const ObjectId usual = spawn_vehicle(sim, "slow", {-1700, -1035, 0});
    const ObjectId lazy = spawn_vehicle(sim, "slow", {-1700, 965, 0});
    sim.execute(cmd::SetVehicleHandling{lazy, HandlingValue::Acceleration, 50});
    sim.submit(cmd::MoveTo{usual, {1700, -1035, 0}});
    sim.submit(cmd::MoveTo{lazy, {1700, 965, 0}});
    for (int i = 0; i < static_cast<int>(2.0f / sim.dt()); ++i) {
        sim.tick();
    }
    CHECK(sim.vehicle_destination(usual).x > 1000);
    CHECK(sim.world().mover(usual)->speed > sim.world().mover(lazy)->speed + 100);
}
