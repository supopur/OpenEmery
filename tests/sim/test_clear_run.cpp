// Free strips and road junctions (clear_run.cpp, docs/sim.md "Clear runs").
#include "oe/sim/simulation.hpp"

#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup run_setup() {
    SimSetup s;
    s.vehicle_sizes["car.e4p"] = {180, 83};
    return s;
}

model::Map crossing_map() {
    model::Map m = test::flat_map();
    test::add_street(m, {{-1900, 0, 0}, {1900, 0, 0}}, 150, "east-west");
    test::add_street(m, {{0, -1900, 0}, {0, 1900, 0}}, 150, "north-south");
    return m;
}

} // namespace

TEST_CASE("clear run: junctions and the streets leaving them") {
    Simulation sim{crossing_map(), run_setup()};
    const auto junctions = sim.road_junctions({100, -50, 0}, 1000);
    REQUIRE(junctions.size() == 1);
    CHECK(std::hypot(junctions[0].x, junctions[0].y) < 1);
    CHECK(sim.road_junctions({1500, 1500, 0}, 100).empty());
    std::vector<float> arms = sim.road_arms({30, 20, 0});
    REQUIRE(arms.size() == 4);
    std::ranges::sort(arms);
    CHECK(std::abs(arms[1]) < 0.01f);
    CHECK(arms[2] == doctest::Approx(std::numbers::pi_v<float> / 2));
    CHECK(sim.road_junctions({100, -50, 0}, 1000) == junctions);

    Simulation bare{test::flat_map(), run_setup()};
    CHECK(bare.road_junctions({0, 0, 0}, 5000).empty());
    CHECK(bare.road_arms({0, 0, 0}).empty());
}

TEST_CASE("clear run: walls and standing vehicles block, the ignored one does not") {
    model::Map map = test::flat_map();
    model::MapObject wall;
    wall.kind = model::MapObjectKind::Object;
    wall.id = 1;
    wall.prototype = "wall.e4p";
    wall.position = {600, 0, 0};
    map.objects.push_back(wall);
    SimSetup setup = run_setup();
    setup.collision["wall.e4p"].push_back({model::CollisionShape::Type::Box, {0, 0, 80}, {20, 200, 80}, {}});
    Simulation sim{map, setup};
    CHECK(sim.clear_run({-1000, 0, 0}, {400, 0, 0}, 100));
    CHECK_FALSE(sim.clear_run({-1000, 0, 0}, {1000, 0, 0}, 100));
    CHECK(sim.clear_run({-1000, 600, 0}, {1000, 600, 0}, 100));

    const ObjectId car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "", {0, 600, 0}, 0, kNoPlayer});
    CHECK_FALSE(sim.clear_run({-1000, 600, 0}, {1000, 600, 0}, 100));
    CHECK(sim.clear_run({-1000, 600, 0}, {1000, 600, 0}, 100, car));
    CHECK(sim.clear_run({-1000, 800, 0}, {1000, 800, 0}, 100));
}

TEST_CASE("clear run: a slope and nonsense are not clear") {
    model::Map map = test::flat_map();
    for (std::uint32_t r = 0; r < 65; ++r) {
        for (std::uint32_t c = 0; c < 65; ++c) {
            const float x = -2048 + 64.0f * static_cast<float>(c);
            map.terrain.heights[r * 65 + c] = std::max(0.0f, x) * 0.3f;
        }
    }
    Simulation sim{map, run_setup()};
    CHECK(sim.clear_run({-1500, 0, 0}, {-200, 0, 0}, 100));
    CHECK_FALSE(sim.clear_run({-200, 0, 0}, {800, 0, 0}, 100));
    CHECK_FALSE(sim.clear_run({-1500, 0, 0}, {-200, 0, 0}, 0));
    CHECK_FALSE(sim.clear_run({-30000, 0, 0}, {0, 0, 0}, 100));
}
