// Hitched vehicles (docs/sim.md "Hitched vehicles").
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup hitch_setup() {
    SimSetup s;
    model::UnitPrototype u;
    u.type = 1;
    u.mover_class = model::MoverClass::Car;
    s.units["truck.e4p"] = u;
    s.vehicle_sizes["truck.e4p"] = {300, 120};
    return s;
}

ObjectId truck(Simulation& sim, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "truck.e4p", "", at, 0, kNoPlayer});
    return id;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

float heading(const Simulation& sim, ObjectId id) {
    return heading_of(sim.world().rotation(sim.world().slot(id)));
}

// Where the follower's pivot is, for one at {120, 0, 0} in its own space.
Vec3 kingpin(const Simulation& sim, ObjectId id) {
    return pos(sim, id) + Vec3{std::cos(heading(sim, id)), std::sin(heading(sim, id)), 0} * 120.0f;
}

cmd::HitchVehicle hitch(ObjectId leader, ObjectId follower, float limit = 180) {
    return {leader, follower, {-100, 0, 0}, {120, 0, 0}, -limit, limit, true};
}

// Slides the leader sideways (+Y) without turning it.
void slide(Simulation& sim, ObjectId leader, int steps) {
    for (int i = 0; i < steps; ++i) {
        sim.execute(cmd::SetPosition{leader, pos(sim, leader) + Vec3{0, 30, 0}});
        sim.tick();
    }
}

} // namespace

TEST_CASE("hitch: a follower is moved onto the pivot and trails behind it") {
    Simulation sim(hitch_setup());
    const ObjectId a = truck(sim, {0, 0, 0});
    const ObjectId b = truck(sim, {900, 700, 0});
    sim.execute(hitch(a, b));
    REQUIRE(sim.hitched_behind(a) == b);
    CHECK(sim.world().mover(b)->loaded_on == a);
    CHECK(pos(sim, b).x == doctest::Approx(-220));
    CHECK(pos(sim, b).y == doctest::Approx(0));

    slide(sim, a, 60);
    CHECK(heading(sim, b) == doctest::Approx(kPi / 2).epsilon(0.05));
    CHECK(kingpin(sim, b).x == doctest::Approx(pos(sim, a).x - 100));
    CHECK(kingpin(sim, b).y == doctest::Approx(pos(sim, a).y));

    // It takes no orders of its own.
    sim.execute(cmd::MoveTo{b, {3000, 3000, 0}, ActionInsert::NewList});
    for (int i = 0; i < 20; ++i) sim.tick();
    CHECK(kingpin(sim, b).y == doctest::Approx(pos(sim, a).y));
}

TEST_CASE("hitch: the angle stays inside its limits") {
    Simulation sim(hitch_setup());
    const ObjectId a = truck(sim, {0, 0, 0});
    const ObjectId b = truck(sim, {-500, 0, 0});
    sim.execute(hitch(a, b, 30));
    slide(sim, a, 60);
    CHECK(heading(sim, b) == doctest::Approx(kPi / 6));
}

TEST_CASE("hitch: unhitching, removal and refusals") {
    Simulation sim(hitch_setup());
    const ObjectId a = truck(sim, {0, 0, 0});
    const ObjectId b = truck(sim, {-500, 0, 0});
    const ObjectId c = truck(sim, {-900, 0, 0});
    sim.execute(hitch(a, a));
    CHECK_FALSE(sim.hitched_behind(a));
    sim.execute(hitch(a, b));
    sim.execute(hitch(a, c)); // already tows one
    CHECK(sim.hitched_behind(a) == b);
    sim.execute(hitch(b, a)); // a circle
    CHECK_FALSE(sim.hitched_behind(b));
    sim.execute(hitch(b, c)); // a second trailer
    CHECK(sim.hitched_behind(b) == c);

    sim.execute(cmd::HitchVehicle{{}, c, {}, {}, 0, 0, false});
    CHECK_FALSE(sim.world().mover(c)->loaded_on);
    const Vec3 left = pos(sim, c);
    slide(sim, a, 5);
    CHECK(pos(sim, c) == left);

    sim.execute(cmd::Remove{a});
    sim.tick();
    REQUIRE(sim.world().mover(b));
    CHECK_FALSE(sim.world().mover(b)->loaded_on);
}
