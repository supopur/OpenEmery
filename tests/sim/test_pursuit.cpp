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
    CHECK(ticks >= 20 * 119); // and nothing stopped it early
    CHECK(s.world().mover(getaway)->gave_up);
    for (int i = 0; i < 20 * 10; ++i) {
        s.tick();
    }
    CHECK(s.world().mover(getaway)->passengers.empty());
    CHECK_FALSE(s.world().mover(gangster)->vehicle);
    CHECK(apart(s, gangster, getaway) > 300);
    CHECK(s.world().mover(police)->actions.empty());
}
