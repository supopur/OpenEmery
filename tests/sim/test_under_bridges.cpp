// Going under bridges (docs/sim.md "Under bridges"): two levels of ground where a street runs
// well above the terrain, for orders, vehicles, people, picking and the nav mesh.
#include "oe/sim/nav_mesh.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

// A bridge 300 units up along X with ramps at its ends, a road beneath it along Y, and a ground
// street from the eastern ramp's foot to the road beneath.
model::Map crossing_map() {
    model::Map map = test::flat_map();
    test::add_street(map, {{-1900, 0, 0}, {-1100, 0, 300}, {1100, 0, 300}, {1900, 0, 0}}, 150, "bridge");
    test::add_street(map, {{0, -1900, 0}, {0, 1500, 0}}, 150, "beneath");
    test::add_street(map, {{1900, 0, 0}, {1900, 1500, 0}, {0, 1500, 0}}, 150, "link");
    return map;
}

struct Trip {
    float highest = 0;
    Vec3 end;
};

Trip send(Simulation& sim, ObjectKind kind, Vec3 from, float heading, Vec3 to, float seconds) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, kind == ObjectKind::Vehicle ? "car.e4p" : "p.e4p", "", from, heading, kNoPlayer});
    sim.execute(cmd::MoveTo{id, to});
    Trip trip;
    const auto ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        trip.highest = std::max(trip.highest, sim.world().position(sim.world().slot(id)).z);
    }
    trip.end = sim.world().position(sim.world().slot(id));
    return trip;
}

SimSetup car_setup() {
    SimSetup setup;
    setup.vehicle_sizes["car.e4p"] = {180, 83};
    return setup;
}

constexpr float kNorth = 1.5707963f;

} // namespace

TEST_CASE("under bridges: a uniformly high street over a flat yard follows the ground") {
    auto map = test::flat_map();
    test::add_street(map, {{-1900, 0, 76}, {-1200, 0, 76}, {1900, 0, 76}}, 80);
    Simulation sim{map, car_setup()};
    CHECK(sim.ground_height(0, 0) == doctest::Approx(0));
    const auto road = sim.roads().nearest({0, 0, 0}, false, 100);
    REQUIRE(road);
    CHECK(road->point.z == doctest::Approx(0));
    const Trip trip = send(sim, ObjectKind::Vehicle, {-1550, -80, 0}, 0, {1550, -80, 0}, 30);
    CHECK(trip.end.x > 1350);
    CHECK(trip.highest < 1);
}

TEST_CASE("under bridges: a low bridge with both ends on dry land keeps its height") {
    auto map = test::flat_map();
    test::set_area(map, 110, 0, 146, 255, 253);
    test::add_street(map, {{-1900, 0, 76}, {1900, 0, 76}}, 80);
    Simulation sim{map, car_setup()};
    CHECK(sim.ground_height(0, 0) == doctest::Approx(76));
    const auto road = sim.roads().nearest({0, 0, 0}, false, 100);
    REQUIRE(road);
    CHECK(road->point.z == doctest::Approx(76));
}

TEST_CASE("under bridges: a height picks the deck or the ground beneath it") {
    Simulation sim{crossing_map(), car_setup()};
    CHECK(sim.ground_height(0, 0) == doctest::Approx(300));
    CHECK(sim.ground_height_near({0, 0, 0}) == doctest::Approx(0));
    CHECK(sim.ground_height_near({0, 0, 300}) == doctest::Approx(300));
    CHECK(sim.ground_height_near({0, 0, -500}) == doctest::Approx(300)); // a height nobody set
    CHECK(sim.ground_height_near({600, 600, 0}) == doctest::Approx(0));
}

TEST_CASE("under bridges: a ray hits a deck only from above") {
    const MapGeometry geometry = MapGeometry::build(crossing_map(), nullptr);
    const auto from_above = geometry.ground_hit({0, -100, 1000}, {0, 0, -1});
    REQUIRE(from_above);
    CHECK(from_above->z == doctest::Approx(300).epsilon(0.01));
    const auto beneath = geometry.ground_hit({0, -1000, 200}, {0, 0.980581f, -0.196116f});
    REQUIRE(beneath);
    CHECK(beneath->z < 5);
    CHECK(std::abs(beneath->y) < 20);
}

TEST_CASE("under bridges: a vehicle ordered under the deck ends there on the ground") {
    Simulation sim{crossing_map(), car_setup()};
    const Trip trip = send(sim, ObjectKind::Vehicle, {0, -1500, 0}, kNorth, {0, 0, 0}, 30);
    CHECK(distance_xy(trip.end, {0, 0, 0}) < 200);
    CHECK(trip.highest < 30);
}

TEST_CASE("under bridges: a vehicle drives through beneath the deck") {
    Simulation sim{crossing_map(), car_setup()};
    const Trip trip = send(sim, ObjectKind::Vehicle, {0, -1500, 0}, kNorth, {0, 1000, 0}, 40);
    CHECK(distance_xy(trip.end, {0, 1000, 0}) < 200);
    CHECK(trip.highest < 30);
}

TEST_CASE("under bridges: a person walks under and through") {
    Simulation sim{crossing_map(), car_setup()};
    const Trip trip = send(sim, ObjectKind::Person, {60, -600, 0}, kNorth, {60, 600, 0}, 40);
    CHECK(distance_xy(trip.end, {60, 600, 0}) < 100);
    CHECK(trip.highest < 30);
}

TEST_CASE("under bridges: a vehicle ordered onto the deck still ends on it") {
    Simulation sim{crossing_map(), car_setup()};
    const Trip trip = send(sim, ObjectKind::Vehicle, {-1850, 0, 0}, 0, {0, 0, 300}, 40);
    CHECK(distance_xy(trip.end, {0, 0, 300}) < 200);
    CHECK(trip.end.z > 290);
}

TEST_CASE("under bridges: a person ordered onto the deck climbs the ramp") {
    // Narrow and not steep: a wide deck reaches half its width back over a steep ramp, and the
    // step there is too high to walk up (docs/sim.md "Under bridges").
    model::Map map = test::flat_map();
    test::add_street(map, {{-1900, 0, 0}, {-900, 0, 150}, {900, 0, 150}, {1900, 0, 0}}, 40, "bridge");
    Simulation sim{map, car_setup()};
    REQUIRE(sim.under_bridge_possible(-600, 0));
    const Trip trip = send(sim, ObjectKind::Person, {-1850, 0, 0}, 0, {-600, 0, 150}, 60);
    CHECK(distance_xy(trip.end, {-600, 0, 150}) < 100);
    CHECK(trip.end.z > 140);
}

TEST_CASE("under bridges: the nav mesh has the ground and the deck") {
    const NavMesh mesh = NavMesh::build(crossing_map());
    REQUIRE_FALSE(mesh.empty());
    NavMeshScratch scratch;
    const auto below = mesh.nearest_passable(MoverClass::Squad, {0, 0, 0}, 100, scratch);
    const auto above = mesh.nearest_passable(MoverClass::Squad, {0, 0, 300}, 100, scratch);
    REQUIRE(below);
    REQUIRE(above);
    CHECK(below->z < 30);
    CHECK(above->z > 270);
    CHECK(mesh.line_passable(MoverClass::Squad, {0, -600, 0}, {0, 600, 0}, scratch));
    CHECK_FALSE(mesh.line_passable(MoverClass::Squad, {0, -600, 0}, {0, 0, 300}, scratch));
    CHECK(mesh.area_at(0, 0) == NavGrid::kRoad); // the deck answers
}
