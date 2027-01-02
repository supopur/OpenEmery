// Local driving (vehicle_local.cpp, docs/sim.md "Vehicles: local driving"): keeping clear of
// corners, driving straight on a straight road, seeing a vehicle round a bend.
#include <doctest/doctest.h>

#include "sim_test_maps.hpp"

#include "oe/sim/simulation.hpp"

#include <cmath>

using namespace oe;
using namespace oe::sim;

namespace {

model::MapObject placed(model::MapObjectKind kind, std::uint32_t id, Vec3 position, Vec3 half = {120, 55, 0}) {
    model::MapObject o;
    o.kind = kind;
    o.id = id;
    o.position = position;
    o.rotation = rotation_z(0);
    o.bounds = {position - Vec3{half.x, half.y, 0}, position + Vec3{half.x, half.y, 150}};
    return o;
}

Vec3 position_of(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

bool run_until_idle(Simulation& sim, ObjectId id, float seconds) {
    for (int i = 0; i < static_cast<int>(seconds / sim.dt()); ++i) {
        sim.tick();
        if (sim.world().mover(id)->actions.empty()) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("local driving: spawned traffic cannot drive through a wall on its path") {
    auto map = test::flat_map();
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "road";
    path.points = {{0, 0, 0}, {1800, 0, 0}};
    auto& spawn = map.entities.emplace_back();
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.reference = "road";
    spawn.points = {{0, 0, 0}};
    spawn.spawn.kind = 1;
    spawn.spawn.limit = 1;
    spawn.spawns = {{"car", 1}};
    map.objects.push_back(placed(model::MapObjectKind::House, 7, {900, 0, 0}, {24, 1500, 0}));
    SimSetup setup;
    setup.traffic = true;
    setup.vehicle_sizes["car"] = {200, 80};
    Simulation sim(map, setup);
    float furthest = 0;
    for (int i = 0; i < 300; ++i) {
        sim.tick();
        for (const auto& m : sim.world().movers()) {
            furthest = std::max(furthest, sim.world().position(m.slot).x);
        }
    }
    CHECK(furthest > 400);
    CHECK(furthest < 900);
    CHECK(sim.driving_stats().static_blocks > 0);
}

TEST_CASE("local driving: traffic spawned in its lane drives off without flipping round") {
    for (const std::uint32_t mode : {0u, 2u}) { // once forward, and a loop
        CAPTURE(mode);
        auto map = test::flat_map();
        test::add_street(map, {{-2000, 0, 0}, {2000, 0, 0}}, 125);
        auto& path = map.entities.emplace_back();
        path.kind = model::MapEntityKind::Path;
        path.name = "road";
        path.points = {{-1900, 0, 0}, {1900, 0, 0}};
        path.path_mode = mode;
        auto& spawn = map.entities.emplace_back();
        spawn.kind = model::MapEntityKind::SpawnPoint;
        spawn.reference = "road";
        spawn.points = {{-1900, 0, 0}};
        spawn.spawn.kind = 1;
        spawn.spawn.limit = 1;
        spawn.spawns = {{"car", 1}};
        SimSetup setup;
        setup.traffic = true;
        setup.vehicle_sizes["car"] = {240, 110};
        Simulation sim(map, setup);
        float heading = 0, turned = 0, off_lane = 0, x = -1900;
        for (int i = 0; i < 100; ++i) {
            sim.tick();
            for (const auto& m : sim.world().movers()) {
                const Vec3 at = sim.world().position(m.slot);
                turned = std::max(turned, std::abs(wrap_angle(m.heading - heading)));
                off_lane = std::max(off_lane, std::abs(at.y + 125)); // half of the half width of 250
                heading = m.heading;
                x = at.x;
            }
        }
        CHECK(x > -800);
        CHECK(turned < 0.3f);
        CHECK(off_lane < 40);
    }
}

TEST_CASE("local driving: a right turn past a house corner poking into the road is taken without touching it") {
    // A street east, then south. The house's corner pokes into the inside of the bend, where
    // the rounded lane would graze it.
    model::Map map = test::flat_map();
    test::add_street(map, {{-1900, 0, 0}, {0, 0, 0}, {0, -1900, 0}}, 150, "bend");
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1300, -150, 0}));
    map.objects.push_back(placed(model::MapObjectKind::House, 8, {-230 - 200, -230 - 200, 0}, {200, 200, 0}));
    Simulation sim(map, {});
    const ObjectId car{7};
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::MoveTo{car, {-150, -1300, 0}});
    REQUIRE(run_until_idle(sim, car, 30));
    CHECK(distance_xy(position_of(sim, car), {-150, -1300, 0}) < 200);
    CHECK(sim.driving_stats().static_blocks == 0);
    CHECK(sim.driving_stats().phasings == 0);
}

TEST_CASE("local driving: a car on the run drives straight down a straight street with the police behind") {
    model::Map map = test::flat_map();
    test::add_street(map, {{-1900, -1200, 0}, {1900, -1200, 0}}, 150, "south");
    test::add_street(map, {{-1900, 1200, 0}, {1900, 1200, 0}}, 150, "north");
    test::add_street(map, {{-1200, -1900, 0}, {-1200, 1900, 0}}, 150, "west");
    test::add_street(map, {{1200, -1900, 0}, {1200, 1900, 0}}, 150, "east");
    Simulation s(map, {});
    const ObjectId getaway = s.world().next_id();
    s.submit(cmd::Spawn{ObjectKind::Vehicle, "car", "car", {-1000, -1350, 0}, 0, kNoPlayer});
    s.tick();
    const ObjectId police = s.world().next_id();
    s.submit(cmd::Spawn{ObjectKind::Vehicle, "patrol", "patrol", {-1500, -1350, 0}, 0, PlayerId{1}});
    s.tick();
    s.submit(cmd::SetMaxSpeed{getaway, 500});
    s.submit(cmd::SetMaxSpeed{police, 600});
    s.submit(cmd::SetVehicleRole{getaway, 28});
    s.submit(cmd::Escape{getaway, 20});
    s.tick();
    s.submit(cmd::Pursue{police, getaway});
    float worst_heading = 0, worst_lane = 0, worst_police_heading = 0;
    for (int i = 0; i < 20 * 15; ++i) {
        s.tick();
        const Mover& car = *s.world().mover(getaway);
        const Vec3 p = position_of(s, getaway);
        if (p.x > -600 && p.x < 800 && std::abs(p.y + 1200) < 400) {
            worst_heading = std::max(worst_heading, std::abs(wrap_angle(car.heading)));
            worst_lane = std::max(worst_lane, std::abs(p.y + 1350));
        }
        const Mover& cop = *s.world().mover(police);
        const Vec3 q = position_of(s, police);
        if (q.x > -600 && q.x < 800 && std::abs(q.y + 1200) < 400) {
            worst_police_heading = std::max(worst_police_heading, std::abs(wrap_angle(cop.heading)));
        }
    }
    CHECK(worst_heading < 0.12f);       // no weaving
    CHECK(worst_lane < 60.0f);          // in its lane, not swerving to the kerb
    CHECK(worst_police_heading < 0.2f); // the pursuer neither
}

TEST_CASE("local driving: a car parked just round a bend is seen and passed without bumping into it") {
    model::Map map = test::flat_map();
    test::add_street(map, {{-1900, 0, 0}, {0, 0, 0}, {0, 1900, 0}}, 150, "bend");
    // Parked in the right-hand lane of the northbound leg, 300 past the corner.
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1300, -150, 0}));
    model::MapObject parked = placed(model::MapObjectKind::Vehicle, 9, {150, 400, 0});
    parked.rotation = rotation_z(kPi / 2);
    map.objects.push_back(parked);
    Simulation sim(map, {});
    const ObjectId car{7};
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::MoveTo{car, {150, 1500, 0}});
    REQUIRE(run_until_idle(sim, car, 30));
    CHECK(distance_xy(position_of(sim, car), {150, 1500, 0}) < 200);
    CHECK(distance_xy(position_of(sim, ObjectId{9}), {150, 400, 0}) < 1);
    CHECK(sim.driving_stats().vehicle_blocks == 0);
    CHECK(sim.driving_stats().ghosts == 0);
    CHECK(sim.driving_stats().phasings == 0);
}

TEST_CASE("local driving: the speed for a bend is set by grip, braking before it") {
    model::Map map = test::flat_map();
    test::add_street(map, {{-1900, 0, 0}, {0, 0, 0}, {0, 1900, 0}}, 150, "bend");
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1800, -150, 0}));
    Simulation sim(map, {});
    const ObjectId car{7};
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::SetMaxSpeed{car, 900});
    sim.submit(cmd::MoveTo{car, {150, 1500, 0}});
    sim.tick();
    float fastest = 0, in_bend = 1e9f;
    for (int i = 0; i < 20 * 20 && !sim.world().mover(car)->actions.empty(); ++i) {
        sim.tick();
        const Vec3 p = position_of(sim, car);
        const float v = std::abs(sim.world().mover(car)->speed);
        fastest = std::max(fastest, v);
        if (p.x > -200 && p.y < 100 && p.y > -300) { // in the corner
            in_bend = std::min(in_bend, v);
        }
    }
    CHECK(fastest > 600);   // speeds up on the straight
    CHECK(in_bend < 420);   // and slows for the corner
    CHECK(in_bend > 150);   // but does not crawl round it
}

TEST_CASE("local driving: a clear response turn keeps full speed until the final approach") {
    for (const auto response : {Response::Lights, Response::LightsAndSiren}) {
        for (const float side : {-1.f, 1.f}) {
            CAPTURE(static_cast<int>(response));
            CAPTURE(side);
            auto map = test::flat_map();
            test::add_street(map, {{-1900, 0, 0}, {}, {0, 1900 * side, 0}}, 150, "bend");
            map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1800, -150, 0}));
            SimSetup setup;
            setup.response.siren_off_distance = 650;
            Simulation sim(map, setup);
            const ObjectId car{7};
            const Vec3 goal{150 * side, 1600 * side, 0};
            constexpr float speed = 500;
            sim.submit(cmd::SetOwner{car, PlayerId{1}});
            sim.submit(cmd::SetMaxSpeed{car, speed});
            sim.submit(cmd::SetResponse{car, response});
            sim.submit(cmd::MoveTo{car, goal});
            bool turning = false, approached = false;
            for (int i = 0; i < 400; ++i) {
                sim.tick();
                const auto& m = *sim.world().mover(car);
                const Vec3 p = position_of(sim, car);
                if (p.x > -800 && side * p.y < 800) {
                    if (side * m.heading > 0.4f && side * m.heading < 1.2f) turning = true;
                    CHECK(m.speed == doctest::Approx(speed));
                }
                const float remaining = distance_xy(p, goal);
                if (remaining < 400 && remaining > 200 && m.speed > 0 &&
                    m.speed <= speed * setup.response.approach_speed) approached = true;
                if (m.actions.empty()) break;
            }
            CHECK(turning);
            CHECK(approached);
            CHECK(sim.world().mover(car)->actions.empty());
            CHECK(distance_xy(position_of(sim, car), goal) < 100);
            CHECK(sim.driving_stats().phasings == 0);
        }
    }
}

TEST_CASE("local driving: a car on the run moves over round a parked car without swinging its nose to the kerb") {
    // A play-test (2026-12-21): the getaway turned its nose into the planters at
    // the kerb. Moving over at a fixed sideways speed swung a car's body across the lane, and
    // the lane check tested the footprint parallel to the lane, so the corner it swung into
    // was never seen.
    model::Map map = test::flat_map();
    test::add_street(map, {{-1900, -1200, 0}, {1900, -1200, 0}}, 150, "south");
    test::add_street(map, {{-1900, 1200, 0}, {1900, 1200, 0}}, 150, "north");
    test::add_street(map, {{-1200, -1900, 0}, {-1200, 1900, 0}}, 150, "west");
    test::add_street(map, {{1200, -1900, 0}, {1200, 1900, 0}}, 150, "east");
    // Parked in the right lane ahead; planters along the right kerb (the road ends at y -1500).
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 20, {-350, -1350, 0}));
    for (int i = 0; i < 8; ++i) {
        map.objects.push_back(placed(model::MapObjectKind::House, 30 + static_cast<std::uint32_t>(i),
                                     {-900.0f + 220.0f * static_cast<float>(i), -1535, 0}, {40, 30, 0}));
    }
    Simulation s(map, {});
    const ObjectId getaway = s.world().next_id();
    s.submit(cmd::Spawn{ObjectKind::Vehicle, "car", "car", {-1000, -1350, 0}, 0, kNoPlayer});
    s.tick();
    s.submit(cmd::SetMaxSpeed{getaway, 500});
    s.submit(cmd::SetVehicleRole{getaway, 28});
    s.submit(cmd::Escape{getaway, 20});
    float worst_heading = 0;
    for (int i = 0; i < 20 * 6; ++i) {
        s.tick();
        const Vec3 p = position_of(s, getaway);
        if (p.x < 700) {
            worst_heading = std::max(worst_heading, std::abs(wrap_angle(s.world().mover(getaway)->heading)));
        }
    }
    CHECK(position_of(s, getaway).x > 300); // got past
    CHECK(worst_heading < 0.45f);           // moved over, did not swing across
    CHECK(s.driving_stats().static_blocks == 0);
    CHECK(s.driving_stats().vehicle_blocks == 0);
}

TEST_CASE("local driving: a car with its nose in a hedge backs out of it and never drives deeper in") {
    // A play-test (2026-12-21): a getaway stood nose first in a hedge, and what a
    // car already overlaps was ignored altogether, so it drove on through the whole hedge into
    // the car park behind. Now it may only move out of it.
    model::Map map = test::flat_map();
    test::add_street(map, {{1200, -1900, 0}, {1200, 1900, 0}}, 150, "east");
    test::add_street(map, {{-1900, -1900, 0}, {1900, -1900, 0}}, 150, "south");
    map.objects.push_back(placed(model::MapObjectKind::House, 40, {890, 0, 0}, {10, 400, 0})); // the hedge
    Simulation s(map, {});
    const ObjectId car = s.world().next_id();
    s.submit(cmd::Spawn{ObjectKind::Vehicle, "car", "car", {1000, 0, 0}, kPi, kNoPlayer});
    s.tick();
    const Mover* m = s.world().mover(car);
    REQUIRE(m);
    const float half_length = std::max(m->params.length, 100.0f) * 0.5f;
    const float half_width = std::max(m->params.width, 60.0f) * 0.5f;
    Obstacle hedge;
    hedge.x = 890;
    hedge.half_length = 400;
    hedge.half_width = 10;
    hedge.heading = kPi / 2;
    const auto depth = [&] {
        const Vec3 p = position_of(s, car);
        Obstacle body;
        body.x = p.x;
        body.y = p.y;
        body.heading = s.world().mover(car)->heading;
        body.half_length = half_length;
        body.half_width = half_width;
        return overlap_depth(body, hedge);
    };
    const float start = depth();
    REQUIRE(start > 0); // the nose is in the hedge
    s.submit(cmd::SetVehicleRole{car, 28});
    s.submit(cmd::Escape{car, 20});
    float worst = start;
    float west = 1e30f;
    for (int i = 0; i < static_cast<int>(8 / s.dt()); ++i) {
        s.tick();
        worst = std::max(worst, depth());
        west = std::min(west, position_of(s, car).x);
    }
    CHECK(worst <= start + 1);
    CHECK(west > 880 - half_length); // never came out on the far side
    CHECK(std::abs(position_of(s, car).x - 890) > 200); // got away from the hedge
}

TEST_CASE("local driving: map traffic follows its lane through junction turns") {
    for (float side : {-1.f, 1.f}) {
        for (float offset : {0.f, 150.f, 250.f}) {
            CAPTURE(side);
            CAPTURE(offset);
            auto map = test::flat_map();
            const Vec3 start{-1800, 0, 0}, end{0, side * 1800, 0};
            if (offset > 0) {
                test::add_street(map, {start, {}, {1800, 0, 0}}, offset);
                test::add_street(map, {{0, -1800, 0}, {}, {0, 1800, 0}}, offset, "cross");
            }
            auto& path = map.entities.emplace_back();
            path.kind = model::MapEntityKind::Path;
            path.name = "turn";
            path.path_mode = 0;
            path.points = {start, {}, end};
            auto car = placed(model::MapObjectKind::Vehicle, 7, {-1800, -offset, 0});
            car.path = "turn";
            map.objects.push_back(car);
            Simulation sim(map, {});
            sim.trace_path(ObjectId{7});
            float heading = 0, turned = 0, error = 0;
            for (int i = 0; i < 300; ++i) {
                sim.tick();
                if (i == 0) {
                    const auto live = sim.path_live();
                    REQUIRE(live.route.size() == 3);
                    CHECK(distance_xy(live.route[1], {side * offset, -offset, 0}) < 1);
                }
                const auto& m = *sim.world().mover(ObjectId{7});
                const Vec3 pos = sim.world().position(m.slot);
                const float dx = pos.x - side * offset, dy = pos.y + offset;
                error = std::max(error, std::min(std::hypot(std::max(dx, 0.f), dy),
                                                 std::hypot(dx, std::min(side * dy, 0.f))));
                turned = std::max(turned, std::abs(wrap_angle(m.heading - heading)));
                heading = m.heading;
                if (m.actions.empty()) break;
            }
            CHECK(side * position_of(sim, ObjectId{7}).y > 1600);
            CHECK(turned < 0.4f);
            CHECK(error < 100);
        }
    }
}

TEST_CASE("local driving: a siren stays in the clear lane beside a planted median") {
    auto map = test::flat_map();
    test::add_street(map, {{-2000, 0, 0}, {0, 0, 0}, {2000, 0, 0}}, 180);
    map.objects.push_back(placed(model::MapObjectKind::House, 5, {-850, 0, 0}, {1100, 100, 0}));
    auto car = placed(model::MapObjectKind::Vehicle, 7, {-1700, -180, 0});
    bool patrol = false;
    SUBCASE("dispatched unit") {}
    SUBCASE("scripted path") {
        patrol = true;
        auto& path = map.entities.emplace_back();
        path.kind = model::MapEntityKind::Path;
        path.name = "road";
        path.points = {{-1700, 0, 0}, {0, 0, 0}, {1700, 0, 0}};
        path.path_mode = 0;
    }
    map.objects.push_back(car);
    Simulation sim(map, {});
    const ObjectId id{7};
    sim.submit(cmd::SetOwner{id, PlayerId{1}});
    sim.submit(cmd::SetResponse{id, Response::LightsAndSiren});
    if (patrol) {
        sim.submit(cmd::FollowPath{id, "road"});
    } else {
        sim.submit(cmd::MoveTo{id, {1700, -180, 0}});
    }
    float drift = 0;
    for (int i = 0; i < 200; ++i) {
        sim.tick();
        const Vec3 at = position_of(sim, id);
        if (at.x > 400) break;
        drift = std::max(drift, std::abs(at.y + 180));
    }
    CHECK(position_of(sim, id).x > 400);
    CHECK(drift < 40);
    CHECK(sim.driving_stats().static_blocks == 0);
}

TEST_CASE("local driving: a lane width change cannot send a shallow bend past the next junction") {
    auto map = test::flat_map();
    const Vec3 start{-1800, 0, 0}, end{1800, 120, 0};
    test::add_street(map, {start, {}, end}, 120);
    map.entities.back().widths[1] = 270;
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "widening";
    path.path_mode = 0;
    path.points = {start, {}, end};
    auto car = placed(model::MapObjectKind::Vehicle, 7, {-1800, -120, 0});
    car.path = "widening";
    map.objects.push_back(car);
    Simulation sim(map, {});
    sim.trace_path(ObjectId{7});
    sim.tick();
    const auto live = sim.path_live();
    REQUIRE(live.route.size() == 3);
    CHECK(std::abs(live.route[1].x) < 100);
    CHECK(live.route[1].y < -150);
    CHECK(live.route[1].y > -220);
    CHECK(run_until_idle(sim, ObjectId{7}, 15));
    CHECK(position_of(sim, ObjectId{7}).x > 1600);
}

TEST_CASE("local driving: spawned cars stay in the authored lane across street width changes") {
    for (float offset : {0.f, 95.f, 210.f}) {
        for (bool backward : {false, true}) {
            CAPTURE(offset);
            CAPTURE(backward);
            auto map = test::flat_map();
            test::add_street(map, {{-1900, 0, 0}, {-500, 0, 0}, {500, 0, 0}, {1900, 0, 0}}, 390);
            map.entities.back().widths[1] = 100;
            test::add_street(map, {{0, -1800, 0}, {0, 1800, 0}}, 170, "cross");
            auto& path = map.entities.emplace_back();
            path.kind = model::MapEntityKind::Path;
            path.name = "lane";
            path.path_mode = backward ? 1 : 0;
            path.points = {{-1800, 0, 0}, {-400, 0, 0}, {400, 0, 0}, {1800, 0, 0}};
            path.widths = {offset, offset, offset};
            auto& spawn = map.entities.emplace_back();
            spawn.kind = model::MapEntityKind::SpawnPoint;
            spawn.reference = "lane";
            spawn.spawn.kind = 1;
            spawn.spawn.limit = 1;
            spawn.spawns = {{"car", 1}};
            SimSetup setup;
            setup.traffic = true;
            Simulation sim(map, setup);
            float error = 0;
            for (int i = 0; i < 400 && !sim.stats().traffic_arrived; ++i) {
                sim.tick();
                for (const Mover& m : sim.world().movers()) {
                    const float y = sim.world().position(m.slot).y;
                    error = std::max(error, std::abs(y - (backward ? offset : -offset)));
                }
            }
            CHECK(sim.stats().traffic_arrived == 1);
            CHECK(error < 1);
        }
    }
}

TEST_CASE("local driving: a loop offsets corners and keeps the closing lane on reversal") {
    auto map = test::flat_map();
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "loop";
    path.path_mode = 2;
    path.points = {{0, 0, 0}, {1200, 0, 0}, {1200, 1200, 0}, {0, 1200, 0}};
    path.widths = {150, 150, 150, 150};
    Simulation sim(map, {});
    const auto& loop = sim.paths().front();
    CHECK(distance_xy(loop.vehicle_point(0, true), {-150, -150, 0}) < 1);
    CHECK(distance_xy(loop.vehicle_point(0, false), {150, 150, 0}) < 1);
    CHECK(distance_xy(loop.vehicle_point(2, true), {1350, 1350, 0}) < 1);
}

TEST_CASE("local driving: queued traffic stays in its own lane while the adjacent stream passes") {
    auto map = test::flat_map();
    test::add_street(map, {{-2000, 0, 0}, {2000, 0, 0}}, 420);
    for (const float offset : {120.f, 320.f}) {
        auto& path = map.entities.emplace_back();
        path.kind = model::MapEntityKind::Path;
        path.name = offset < 200 ? "inner" : "outer";
        path.points = {{-1800, 0, 0}, {1800, 0, 0}};
        path.widths = {offset};
    }
    const auto add = [&](std::uint32_t id, float x, bool outer) {
        auto car = placed(model::MapObjectKind::Vehicle, id, {x, outer ? -320.f : -120.f, 0});
        car.path = outer ? "outer" : "inner";
        map.objects.push_back(car);
    };
    add(1, 500, true);
    add(2, -500, true);
    add(3, -1200, true);
    add(4, -1500, false);
    Simulation sim(map, {});
    sim.submit(cmd::SetPathPaused{ObjectId{1}, true});
    float error = 0;
    for (int i = 0; i < 20 * 12; ++i) {
        sim.tick();
        for (const auto& m : sim.world().movers()) {
            const float y = m.id == ObjectId{4} ? -120.f : -320.f;
            error = std::max(error, std::abs(sim.world().position(m.slot).y - y));
        }
    }
    CHECK(error < 1);
    CHECK(position_of(sim, ObjectId{4}).x > 1600);
    CHECK(position_of(sim, ObjectId{2}).x < 300);
    CHECK(position_of(sim, ObjectId{3}).x < position_of(sim, ObjectId{2}).x - 200);
    // Let cars leave at the end of the outer path instead of parking there.
    sim.submit(cmd::SetPathOnFinishDeleteObject{1, true});
    sim.submit(cmd::SetPathPaused{ObjectId{1}, false});
    for (int i = 0; i < 20 * 15 && sim.world().exists(ObjectId{3}); ++i) {
        sim.tick();
    }
    CHECK_FALSE(sim.world().exists(ObjectId{3}));
}

TEST_CASE("local driving: a car leaves a walled yard by its gate, not towards the nearest street") {
    // The street south is 700 away behind the wall; the gate opens north, onto the other street.
    model::Map map = test::flat_map();
    test::add_street(map, {{-1900, -900, 0}, {1900, -900, 0}}, 120, "south");
    test::add_street(map, {{-1900, 1200, 0}, {1900, 1200, 0}}, 120, "north");
    test::add_street(map, {{1500, -900, 0}, {1500, 1200, 0}}, 120, "east");
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {0, -100, 0}));
    map.objects.push_back(placed(model::MapObjectKind::House, 8, {0, -500, 0}, {600, 20, 0}));
    map.objects.push_back(placed(model::MapObjectKind::House, 9, {-600, 0, 0}, {20, 500, 0}));
    map.objects.push_back(placed(model::MapObjectKind::House, 10, {600, 0, 0}, {20, 500, 0}));
    map.objects.push_back(placed(model::MapObjectKind::House, 11, {-400, 500, 0}, {220, 20, 0}));
    map.objects.push_back(placed(model::MapObjectKind::House, 12, {400, 500, 0}, {220, 20, 0}));
    Simulation sim(map, {});
    const ObjectId car{7};
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::MoveTo{car, {-1200, -960, 0}});
    REQUIRE(run_until_idle(sim, car, 60));
    CHECK(distance_xy(position_of(sim, car), {-1200, -960, 0}) < 250);
    CHECK(sim.driving_stats().static_blocks == 0);
    CHECK(sim.driving_stats().phasings == 0);
}

TEST_CASE("local driving: a car past which a wall was built gives its order up instead of standing for ever") {
    model::Map map = test::flat_map();
    test::add_street(map, {{-1900, 0, 0}, {1900, 0, 0}}, 120, "street");
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1500, -120, 0}));
    map.objects.push_back(placed(model::MapObjectKind::House, 8, {600, 0, 0}, {30, 2040, 0}));
    Simulation sim(map, {});
    const ObjectId car{7};
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::MoveTo{car, {1500, 0, 0}});
    CHECK(run_until_idle(sim, car, 150));
    CHECK(position_of(sim, car).x < 600);
}

TEST_CASE("local driving: a car goes round a person who stands in its way") {
    model::Map map = test::flat_map();
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {0, 0, 0}));
    Simulation sim(map, {});
    const ObjectId car{7};
    const ObjectId person = sim.world().next_id();
    // At the corner of its bonnet: a step that touches no more than now was "free" to the plan.
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "bystander", {139, 40, 0}, 0, kNoPlayer});
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::MoveTo{car, {1500, 0, 0}});
    REQUIRE(run_until_idle(sim, car, 60));
    CHECK(distance_xy(position_of(sim, car), {1500, 0, 0}) < 200);
    CHECK(distance_xy(position_of(sim, person), {139, 40, 0}) < 1);
}

TEST_CASE("local driving: the way a person beside the bonnet faces makes no plan the driver refuses") {
    // The car stands askew: a box turned with the person is up to 6 units narrower towards it than
    // the driver's, and a plan past the one touched the other.
    constexpr float kHeading = 0.43f;
    const Vec3 ahead{std::cos(kHeading), std::sin(kHeading), 0}, right{ahead.y, -ahead.x, 0};
    for (const float gap : {18.5f, 20.f, 22.f, 23.f, 24.f}) {
        CAPTURE(gap);
        Simulation sim(test::flat_map(), {});
        const ObjectId car = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "car", {}, kHeading, PlayerId{1}});
        const MoverParams& size = sim.world().mover(car)->params;
        const Vec3 beside = ahead * (std::max(size.length, 100.f) * 0.5f + 30) +
                            right * (std::max(size.width, 60.f) * 0.5f + gap);
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "bystander", beside, kHeading, kNoPlayer});
        const Vec3 goal = ahead * 1500;
        sim.submit(cmd::MoveTo{car, goal});
        float blocked = 0;
        for (int tick = 0; tick < 600; ++tick) {
            sim.tick();
            blocked = std::max(blocked, sim.world().mover(car)->blocked_time);
        }
        CHECK(blocked == 0);
        CHECK(distance_xy(position_of(sim, car), goal) < 200);
    }
}

TEST_CASE("local driving: a stopped car at the side of a wide street is passed without a planned manoeuvre") {
    model::Map map = test::flat_map();
    test::add_street(map, {{-2000, 0, 0}, {2000, 0, 0}}, 150);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1700, -150, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 8, {0, -200, 0}));
    Simulation sim(map, {});
    const ObjectId car{7};
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::MoveTo{car, {1700, -150, 0}});
    sim.tick();
    for (const Waypoint& point : sim.world().mover(car)->route) {
        CHECK(point.gear == 0);
    }
    REQUIRE(run_until_idle(sim, car, 30));
    CHECK(distance_xy(position_of(sim, car), {1700, -150, 0}) < 200);
    CHECK(sim.driving_stats().vehicle_blocks == 0);
}

TEST_CASE("local driving: bridge crossing keeps height smooth and does not slow or block on bridge collision") {
    model::Map map = test::flat_map();
    // River valley from x = -600 to +600 sloping down to z = -200, with water in the middle.
    for (std::uint32_t row = 0; row < map.terrain.height; ++row) {
        for (std::uint32_t col = 0; col < map.terrain.width; ++col) {
            const float x = map.terrain.origin.x + static_cast<float>(col) * map.terrain.spacing;
            if (std::abs(x) < 600.0f) {
                const float t = 1.0f - std::abs(x) / 600.0f;
                map.terrain.heights[std::size_t{row} * map.terrain.width + col] = -200.0f * t;
            }
        }
    }
    test::set_area(map, 108, 0, 148, 255, 253); // water band across the valley
    test::add_street(map, {{-1800, 0, 0}, {1800, 0, 0}}, 65); // narrow bridge (half_width = 130)
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1500, -50, 0}));
    auto bridge = placed(model::MapObjectKind::Object, 8, {0, 0, 0}, {600, 180, 0});
    bridge.prototype = "Prototypes/Objects/Bridges/bridge01.e4p";
    map.objects.push_back(bridge);

    SimSetup setup;
    setup.collision["prototypes/objects/bridges/bridge01.e4p"] = {
        // End abutments across the road (like bridge01.e4p) and side railings beside it.
        {model::CollisionShape::Type::Box, {-500, 0, 0}, {100, 200, 150}, {}},
        {model::CollisionShape::Type::Box, {500, 0, 0}, {100, 200, 150}, {}},
        {model::CollisionShape::Type::Box, {0, -180, 50}, {500, 10, 80}, {}},
        {model::CollisionShape::Type::Box, {0, 180, 50}, {500, 10, 80}, {}},
    };
    Simulation sim(map, setup);
    CHECK(sim.ground_height(0, 0) == doctest::Approx(0.0f));

    const ObjectId car{7};
    sim.submit(cmd::SetOwner{car, PlayerId{1}});
    sim.submit(cmd::MoveTo{car, {1500, -50, 0}});
    float min_z = 0, max_dz = 0, min_bridge_speed = 1e9f;
    float prev_z = position_of(sim, car).z;
    bool reached = false;
    for (int i = 0; i < 400; ++i) {
        sim.tick();
        const Mover* m = sim.world().mover(car);
        const Vec3 p = position_of(sim, car);
        min_z = std::min(min_z, p.z);
        max_dz = std::max(max_dz, std::abs(p.z - prev_z));
        prev_z = p.z;
        if (p.x > -800 && p.x < 800) {
            min_bridge_speed = std::min(min_bridge_speed, m->speed);
        }
        if (m->actions.empty()) {
            reached = true;
            break;
        }
    }
    CHECK(reached);
    CHECK(min_z >= -1.0f);
    CHECK(max_dz < 5.0f);
    CHECK(min_bridge_speed > 200.0f);
    CHECK(sim.driving_stats().static_blocks == 0);
}

TEST_CASE("local driving: blue_lights_full_response promotes blue lights to LightsAndSiren") {
    for (bool full : {false, true}) {
        CAPTURE(full);
        auto map = test::flat_map();
        map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {0, 0, 0}));
        SimSetup setup;
        setup.blue_lights_full_response = full;
        Simulation sim(map, std::move(setup));
        const ObjectId id{7};
        sim.submit(cmd::SetOwner{id, PlayerId{1}});
        sim.submit(cmd::SetLight{id, LightKind::Blue, 1});
        sim.tick();
        const Mover* m = sim.world().mover(id);
        REQUIRE(m != nullptr);
        CHECK(m->response == (full ? Response::LightsAndSiren : Response::Lights));
        sim.submit(cmd::SetLight{id, LightKind::Blue, 0});
        sim.tick();
        CHECK(m->response == Response::None);
    }
}

TEST_CASE("local driving: full siren response drops on approach and restores on the next trip") {
    auto map = test::flat_map();
    test::add_street(map, {{-1900, 0, 0}, {1900, 0, 0}}, 170);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1800, -85, 0}));
    SimSetup setup;
    setup.blue_lights_full_response = true;
    Simulation sim(map, std::move(setup));
    const ObjectId id{7};
    sim.submit(cmd::SetOwner{id, PlayerId{1}});
    sim.submit(cmd::SetLight{id, LightKind::Blue, 1});
    sim.submit(cmd::MoveTo{id, {-1000, -85, 0}});
    for (int i = 0; i < 10; ++i) {
        sim.tick();
    }
    const Mover* m = sim.world().mover(id);
    REQUIRE(m != nullptr);
    CHECK(m->response == Response::Lights);
    sim.submit(cmd::MoveTo{id, {1800, -85, 0}});
    sim.tick();
    CHECK(m->response == Response::LightsAndSiren);
}

TEST_CASE("local driving: a siren passes a row of slower cars without stopping behind them") {
    auto map = test::flat_map();
    test::add_street(map, {{-2000, 0, 0}, {2000, 0, 0}}, 250);
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "lane";
    path.points = {{-1900, 0, 0}, {1900, 0, 0}};
    path.path_mode = 0;
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1850, -125, 0}));
    for (std::uint32_t id : {8u, 9u}) {
        auto car = placed(model::MapObjectKind::Vehicle, id, {id == 8 ? -1100.f : -700.f, -125, 0});
        car.path = "lane";
        map.objects.push_back(car);
    }
    SimSetup setup;
    Simulation sim(map, setup);
    const ObjectId siren{7};
    sim.submit(cmd::SetOwner{siren, PlayerId{1}});
    sim.submit(cmd::SetResponse{siren, Response::LightsAndSiren});
    // The cars ahead do not pull over: the siren has to find its own way.
    sim.submit(cmd::SetData{DataOwner::of(siren), "oe.response.yield", data_bool(false)});
    sim.submit(cmd::SetMaxSpeed{ObjectId{8}, 120});
    sim.submit(cmd::SetMaxSpeed{ObjectId{9}, 120});
    sim.submit(cmd::MoveTo{siren, {1700, -125, 0}});
    CHECK(run_until_idle(sim, siren, 25));
    CHECK(position_of(sim, siren).x > 1400);
    CHECK(position_of(sim, siren).x > position_of(sim, ObjectId{9}).x);
    CHECK(sim.driving_stats().vehicle_blocks == 0);
}

TEST_CASE("local driving: traffic pulls to the kerb and stops for a siren behind it, then drives on") {
    auto map = test::flat_map();
    test::add_street(map, {{-2000, 0, 0}, {2000, 0, 0}}, 250);
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "lane";
    path.points = {{-1900, 0, 0}, {1900, 0, 0}};
    path.path_mode = 0;
    auto car = placed(model::MapObjectKind::Vehicle, 8, {-1100, -125, 0});
    car.path = "lane";
    map.objects.push_back(car);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1850, -125, 0}));
    Simulation sim(map, {});
    const ObjectId siren{7};
    sim.submit(cmd::SetOwner{siren, PlayerId{1}});
    sim.submit(cmd::SetResponse{siren, Response::LightsAndSiren});
    sim.submit(cmd::MoveTo{siren, {1700, -125, 0}});
    bool stopped = false;
    float furthest_right = 0;
    sim.tick(); // the order is taken
    for (int i = 0; i < 25 * 20 && !sim.world().mover(siren)->actions.empty(); ++i) {
        sim.tick();
        stopped = stopped || sim.world().mover(ObjectId{8})->making_way;
        furthest_right = std::min(furthest_right, position_of(sim, ObjectId{8}).y);
    }
    CHECK(stopped);
    CHECK(furthest_right < -160);
    CHECK(position_of(sim, siren).x > 1400);
    CHECK_FALSE(sim.world().mover(ObjectId{8})->making_way);
}

TEST_CASE("local driving: a siren takes a junction without waiting for crossing traffic") {
    auto map = test::flat_map();
    test::add_street(map, {{-1900, 0, 0}, {0, 0, 0}, {1900, 0, 0}}, 170);
    test::add_street(map, {{0, -1900, 0}, {0, 0, 0}, {0, 1900, 0}}, 170, "cross");
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "north";
    path.points = {{0, -1700, 0}, {0, 0, 0}, {0, 1800, 0}};
    path.path_mode = 0;
    auto car = placed(model::MapObjectKind::Vehicle, 8, {170, -650, 0});
    car.rotation = rotation_z(1.5707963f);
    car.path = "north";
    map.objects.push_back(car);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1200, -170, 0}));
    Simulation sim(map, {});
    const ObjectId siren{7};
    sim.submit(cmd::SetOwner{siren, PlayerId{1}});
    sim.submit(cmd::SetResponse{siren, Response::LightsAndSiren});
    sim.submit(cmd::SetMaxSpeed{ObjectId{8}, 200}); // it reaches the junction first
    sim.submit(cmd::MoveTo{siren, {1700, -170, 0}});
    float slowest = 1e9f, off_lane = 0;
    for (int i = 0; i < 25 * 20; ++i) {
        sim.tick();
        const Vec3 at = position_of(sim, siren);
        if (at.x > -800 && at.x < 500) {
            slowest = std::min(slowest, std::abs(sim.world().mover(siren)->speed));
            off_lane = std::max(off_lane, std::abs(at.y + 170));
        }
    }
    CHECK(position_of(sim, siren).x > 1400);
    CHECK(slowest > 80);
    CHECK(off_lane < 70); // it keeps its lane, not the middle of the road
    CHECK(sim.driving_stats().vehicle_blocks == 0);
}

TEST_CASE("local driving: choose a clear line before reaching a parked car beside a fence") {
    auto map = test::flat_map();
    test::add_street(map, {{-2000, 0, 0}, {2000, 0, 0}}, 100);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {-1700, -100, 0}));
    map.objects.push_back(placed(model::MapObjectKind::House, 9, {0, 115, 0}, {1700, 10, 0}));
    SUBCASE("the lane limit fits between the parked car and fence") {
        map.objects.push_back(placed(model::MapObjectKind::Vehicle, 8, {0, -110, 0}));
    }
    SUBCASE("the parked car lies beyond the initial traffic horizon") {
        map.objects.push_back(placed(model::MapObjectKind::Vehicle, 8, {1100, -100, 0}));
    }
    SUBCASE("a tree instead of a parked car") {
        map.objects.push_back(placed(model::MapObjectKind::House, 8, {0, -100, 0}, {18, 18, 0}));
    }
    Simulation sim(map, {});
    const ObjectId car{7};
    sim.execute(cmd::SetOwner{car, PlayerId{1}});
    sim.execute(cmd::MoveTo{car, {1700, -100, 0}});
    REQUIRE(run_until_idle(sim, car, 20));
    CHECK(distance_xy(position_of(sim, car), {1700, -100, 0}) < 200);
    const auto& stats = sim.driving_stats();
    CHECK(stats.static_blocks == 0);
    CHECK(stats.vehicle_blocks == 0);
    CHECK(stats.ghosts == 0);
    CHECK(stats.phasings == 0);
}
