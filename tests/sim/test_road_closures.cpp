#include "sim_test_maps.hpp"

#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

constexpr ObjectId kCar{7};

// A block of streets; the bottom one has a middle stretch of its own, from x = -500 to 500.
model::Map block_map() {
    auto map = test::flat_map();
    test::add_street(map, {{-1500, -600, 0}, {-500, -600, 0}, {500, -600, 0}, {1500, -600, 0}}, 150);
    test::add_street(map, {{1500, -600, 0}, {1500, 600, 0}, {-1500, 600, 0}, {-1500, -600, 0}}, 150);
    auto& car = map.objects.emplace_back();
    car.kind = model::MapObjectKind::Vehicle;
    car.id = kCar.value;
    car.position = {-1200, -600, 0};
    car.rotation = rotation_z(0);
    car.bounds = {car.position - Vec3{120, 55, 0}, car.position + Vec3{120, 55, 150}};
    return map;
}

float highest(const std::vector<Vec3>& points) {
    float y = -1e9f;
    for (const Vec3& p : points) {
        y = std::max(y, p.y);
    }
    return y;
}

model::Map signal_map() {
    auto map = test::flat_map();
    for (int i = 0; i < 2; ++i) {
        auto& line = map.entities.emplace_back();
        line.kind = model::MapEntityKind::VirtualObject;
        line.name = "traffic_1_" + std::to_string(i);
        const float y = i == 0 ? 900.f : 1100.f;
        line.area.emplace().points = {{-900, y, 0}, {-500, y, 0}, {-500, y + 20, 0}, {-900, y + 20, 0}};
    }
    return map;
}

void run(Simulation& sim, float seconds) {
    for (int i = 0; i < static_cast<int>(seconds / sim.dt()); ++i) {
        sim.tick();
    }
}

} // namespace

TEST_CASE("road closures: routes go round a closed stretch and come back when it opens") {
    const auto map = block_map();
    Simulation sim(map, {});
    const Vec3 target{1200, -600, 0};
    CHECK(sim.road_closure_count() == 0);
    CHECK(highest(sim.find_vehicle_route(kCar, target)) < -400);

    const auto closure = sim.next_road_closure();
    sim.execute(cmd::CloseRoad{closure, {-200, -600, 0}, {200, -600, 0}, 0, 3});
    CHECK(sim.road_closure_count() == 1);
    CHECK(sim.road_closed({0, -600, 0}));
    CHECK_FALSE(sim.road_closed({0, 600, 0}));
    CHECK(highest(sim.find_vehicle_route(kCar, target)) > 400);

    sim.execute(cmd::OpenRoad{closure});
    CHECK(sim.road_closure_count() == 0);
    CHECK_FALSE(sim.road_closed({0, -600, 0}));
    CHECK(highest(sim.find_vehicle_route(kCar, target)) < -400);
    // Numbers are not used again, and nothing is closed where there is no road.
    sim.execute(cmd::CloseRoad{closure, {0, 0, 0}, {0, 0, 0}, 700, 3});
    CHECK(sim.road_closure_count() == 0);
    sim.execute(cmd::CloseRoad{sim.next_road_closure(), {0, 0, 0}, {0, 0, 0}, 50, 3});
    CHECK(sim.road_closure_count() == 0);
}

TEST_CASE("road closures: who a closure is for, and a vehicle already under way") {
    const auto map = block_map();
    Simulation sim(map, {});
    const Vec3 target{1200, -600, 0};
    sim.execute(cmd::CloseRoad{sim.next_road_closure(), {0, -600, 0}, {0, -600, 0}, 100, kRoadUnits});
    CHECK(highest(sim.find_vehicle_route(kCar, target)) < -400); // the car is nobody's
    sim.execute(cmd::SetCommandable{kCar, true});
    CHECK(highest(sim.find_vehicle_route(kCar, target)) > 400);

    sim.execute(cmd::OpenRoad{1});
    sim.execute(cmd::MoveTo{kCar, target});
    run(sim, 0.5f);
    REQUIRE(sim.world().mover(kCar)->route.size() >= 2);
    sim.execute(cmd::CloseRoad{sim.next_road_closure(), {0, -600, 0}, {0, -600, 0}, 100, kRoadUnits});
    run(sim, 0.2f);
    float top = -1e9f;
    for (const Waypoint& w : sim.world().mover(kCar)->route) {
        top = std::max(top, w.position.y);
    }
    CHECK(top > 400);
}

TEST_CASE("road closures: a target reachable only along a closed road fails the order") {
    auto map = test::flat_map();
    test::add_street(map, {{-1800, 0, 0}, {-500, 0, 0}, {500, 0, 0}, {1800, 0, 0}}, 180);
    auto& car = map.objects.emplace_back();
    car.kind = model::MapObjectKind::Vehicle;
    car.id = kCar.value;
    car.position = {-1500, 0, 0};
    car.rotation = rotation_z(0);
    car.bounds = {car.position - Vec3{120, 55, 0}, car.position + Vec3{120, 55, 150}};
    Simulation sim(map, {});
    sim.execute(cmd::CloseRoad{sim.next_road_closure(), {0, 0, 0}, {0, 0, 0}, 100, 3});
    CHECK(sim.find_vehicle_route(kCar, {1500, 0, 0}).empty());
}

TEST_CASE("road closures: traffic on a map path does not drive into a closed stretch") {
    auto map = test::flat_map();
    test::add_street(map, {{-1900, 0, 0}, {0, 0, 0}, {700, 0, 0}, {2000, 0, 0}}, 150);
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "through";
    path.points = {{-1900, 0, 0}, {2000, 0, 0}};
    auto& car = map.objects.emplace_back();
    car.kind = model::MapObjectKind::Vehicle;
    car.id = kCar.value;
    car.position = {-1100, 0, 0};
    car.rotation = rotation_z(0);
    car.bounds = {car.position - Vec3{120, 55, 0}, car.position + Vec3{120, 55, 150}};
    car.path = "through";
    Simulation sim(map, {});
    sim.execute(cmd::CloseRoad{sim.next_road_closure(), {300, 0, 0}, {300, 0, 0}, 100, kRoadTraffic});
    float furthest = -2000;
    for (int i = 0; i < 300 && sim.world().exists(kCar); ++i) {
        sim.tick();
        if (sim.world().exists(kCar)) {
            furthest = std::max(furthest, sim.world().position(sim.world().slot(kCar)).x);
        }
    }
    CHECK(furthest < 100);
}

TEST_CASE("signals: a held phase and the all red and off modes") {
    const auto map = signal_map();
    Simulation sim(map, {});
    REQUIRE(sim.signal_count() == 1);
    CHECK(sim.nearest_signal(sim.signal_position(0), 10) == 0);
    CHECK(sim.nearest_signal({5000, 5000, 0}, 10) == -1);
    CHECK(sim.signal_phase(1) == -1);
    CHECK(sim.signal_mode(-1) == -1);
    REQUIRE(sim.signal_phase_count(0) == 2);
    const int first = sim.signal_phase(0);
    const int other = 1 - first;

    sim.execute(cmd::SetSignalPhase{0, other, 100});
    CHECK(sim.signal_step(0) == 1); // yellow first
    CHECK(sim.signal_phase(0) == first);
    run(sim, 8);
    CHECK(sim.signal_phase(0) == other);
    CHECK(sim.signal_step(0) == 0);
    run(sim, 60);
    CHECK(sim.signal_phase(0) == other);

    sim.execute(cmd::SetSignalPhase{0, 5, 10});
    sim.execute(cmd::SetSignalPhase{0, first, -1});
    CHECK(sim.signal_step(0) == 0);

    sim.execute(cmd::SetSignalMode{0, kSignalModeAllRed});
    run(sim, 60);
    CHECK(sim.signal_mode(0) == kSignalModeAllRed);
    CHECK(sim.signal_step(0) == 2);
    sim.execute(cmd::SetSignalMode{0, kSignalModeOff});
    CHECK(sim.signal_step(0) == -1);
    sim.execute(cmd::SetSignalMode{0, 9});
    CHECK(sim.signal_mode(0) == kSignalModeOff);
    sim.execute(cmd::SetSignalMode{0, kSignalModeNormal});
    run(sim, 8);
    CHECK(sim.signal_step(0) == 0);
}
