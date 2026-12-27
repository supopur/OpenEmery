// What is left on a vehicle (vehicle_damage.cpp, docs/sim.md "Vehicle damage"): dents, what they
// did to a door, debris, repair and the trapped person.
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <variant>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup damage_setup() {
    SimSetup s;
    s.vehicle_sizes["car.e4p"] = {180, 83};
    s.vehicle_sizes["shell.e4p"] = {180, 83};
    s.units["car.e4p"].doors = {{{20, -40, 30}, model::DoorUse::Person, false, "door", "", 1}};
    return s;
}

struct Wreck {
    Simulation sim{damage_setup()};
    ObjectId car;
    int rejected = 0;
    explicit Wreck(const char* prototype = "car.e4p") {
        car = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, prototype, "", {0, 0, 0}, 0, kNoPlayer});
        tick();
    }
    void tick() {
        sim.tick();
        for (const Event& e : sim.events()) {
            rejected += std::holds_alternative<event::CommandRejected>(e) ? 1 : 0;
        }
    }
    void dent(Vec3 point, Vec3 direction, float depth) { sim.execute(cmd::DentVehicle{car, point, direction, depth}); }
    bool refused(const Command& command) {
        const int before = rejected;
        sim.execute(command);
        tick();
        return rejected == before + 1;
    }
    ObjectId spawn_person(Vec3 at) {
        const ObjectId id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "p.e4p", "", at, 0, kNoPlayer});
        return id;
    }
    Vec3 pos(ObjectId id) const { return sim.world().position(sim.world().slot(id)); }
};

} // namespace

TEST_CASE("vehicle damage: a dent lands on the side it came through") {
    Wreck w;
    w.dent({10, -80, 25}, {0, 3, 0}, 100);
    REQUIRE(w.sim.dents(w.car));
    REQUIRE(w.sim.dents(w.car)->size() == 1);
    const Dent d = w.sim.dents(w.car)->at(0);
    CHECK(d.point.x == doctest::Approx(10));
    CHECK(d.point.y == doctest::Approx(-41.5));
    CHECK(d.point.z == doctest::Approx(25));
    CHECK(d.direction.y == doctest::Approx(1));
    CHECK(d.depth == 60); // clamped
    Snapshot snapshot;
    w.sim.write_snapshot(snapshot);
    REQUIRE(snapshot.vehicle_dents.size() == 1);
    CHECK(snapshot.vehicle_dents[0].id == w.car);
}

TEST_CASE("vehicle damage: the world's blow turns with the vehicle") {
    Wreck w;
    w.sim.execute(cmd::SetHeading{w.car, std::numbers::pi_v<float> / 2});
    w.dent({90, 0, 25}, {-1, 0, 0}, 20); // from the east: the right side of a car that faces north
    REQUIRE(w.sim.dents(w.car));
    const Dent d = w.sim.dents(w.car)->at(0);
    CHECK(d.point.y == doctest::Approx(-41.5));
    CHECK(d.direction.y == doctest::Approx(1));
}

TEST_CASE("vehicle damage: close blows merge and six are kept") {
    Wreck w;
    w.dent({0, -41.5f, 25}, {0, 1, 0}, 10);
    w.dent({5, -41.5f, 25}, {0, 1, 0}, 30); // deeper: replaces
    w.dent({8, -41.5f, 25}, {0, 1, 0}, 5);  // shallower: nothing
    REQUIRE(w.sim.dents(w.car)->size() == 1);
    CHECK(w.sim.dents(w.car)->at(0).depth == 30);
    for (int i = 0; i < 10; ++i) {
        w.dent({-90 + 30.0f * static_cast<float>(i), 41.5f, 25}, {0, -1, 0}, 10);
    }
    CHECK(w.sim.dents(w.car)->size() == kMaxVehicleDents);
}

TEST_CASE("vehicle damage: bad blows are refused, and nothing of none is kept") {
    Wreck w;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(w.refused(cmd::DentVehicle{ObjectId{9999}, {}, {0, 1, 0}, 10}));
    CHECK(w.refused(cmd::DentVehicle{w.car, {nan, 0, 0}, {0, 1, 0}, 10}));
    CHECK(w.refused(cmd::DentVehicle{w.car, {}, {0, 0, 1}, 10})); // from above
    CHECK(w.refused(cmd::DentVehicle{w.car, {}, {}, 10}));
    CHECK(w.refused(cmd::DentVehicle{w.car, {}, {0, 1, 0}, nan}));
    CHECK(w.refused(cmd::ThrowDebris{w.car, {}, {}, 100}));
    CHECK(w.refused(cmd::ThrowDebris{w.car, {}, {1, 0, 0}, -1}));
    CHECK(w.refused(cmd::FreeEnclosedPerson{w.car})); // nobody
    w.dent({0, -41.5f, 25}, {0, 1, 0}, -5);
    CHECK(w.sim.dents(w.car) == nullptr);
}

TEST_CASE("vehicle damage: a deep dent by the door crushes its opening, repair undoes it") {
    Wreck w;
    CHECK(w.sim.door_crush(w.car).push == 0);
    w.dent({-10, -41.5f, 25}, {0, 1, 0}, 42);
    CHECK(w.sim.door_crush(w.car).push > 20);
    w.sim.execute(cmd::RepairVehicle{w.car});
    CHECK(w.sim.dents(w.car) == nullptr);
    CHECK(w.sim.door_crush(w.car).push == 0);
}

TEST_CASE("vehicle damage: another prototype or removal drops the dents") {
    Wreck w;
    w.dent({0, -41.5f, 25}, {0, 1, 0}, 10);
    w.sim.execute(cmd::ChangePrototype{w.car, "shell.e4p"});
    CHECK(w.sim.vehicle_dents().empty());
    w.dent({0, -41.5f, 25}, {0, 1, 0}, 10);
    w.sim.execute(cmd::Remove{w.car});
    w.tick();
    CHECK(w.sim.vehicle_dents().empty());
}

TEST_CASE("vehicle damage: thrown debris reaches the views once") {
    Wreck w;
    w.sim.execute(cmd::ThrowDebris{w.car, {1, 2, 3}, {0, -5, 0}, 100000});
    w.tick();
    Snapshot snapshot;
    w.sim.write_snapshot(snapshot);
    REQUIRE(snapshot.recent_combat_events.size() == 1);
    const auto* debris = std::get_if<event::VehicleDebris>(&snapshot.recent_combat_events[0].event);
    REQUIRE(debris);
    CHECK(debris->vehicle == w.car);
    CHECK(debris->out.y == doctest::Approx(-1));
    CHECK(debris->strength == 2500);
}

TEST_CASE("vehicle damage: the trapped get out beside the door, or beside the vehicle") {
    for (const char* prototype : {"car.e4p", "shell.e4p"}) {
        CAPTURE(prototype);
        Wreck w(prototype);
        const ObjectId person = w.spawn_person({0, 600, 0});
        w.sim.execute(cmd::SetEnclosedPerson{w.car, person});
        w.sim.execute(cmd::FreeEnclosedPerson{w.car});
        w.tick();
        CHECK(w.rejected == 0);
        CHECK_FALSE(w.sim.world().mover(w.car)->enclosed_person);
        CHECK((w.sim.world().flags(w.sim.world().slot(person)) & kHidden) == 0);
        CHECK(w.pos(person).y < -41.5f);
        CHECK(std::hypot(w.pos(person).x, w.pos(person).y) < 300);
    }
}
