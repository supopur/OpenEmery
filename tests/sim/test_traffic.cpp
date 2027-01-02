#include "sim_test_maps.hpp"

#include "simulation_fixture.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <string>
#include <thread>
#include <vector>

using namespace oe;
using namespace oe::sim;

using oe::sim::test::placed;
using oe::sim::test::position_of;
using oe::sim::test::run_until_idle;
using oe::sim::test::count_events;

TEST_CASE("simulation: vehicles keep moving through gentle map path bends and past a loop start") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.kind = model::MapEntityKind::Path;
    path.name = "patrol";
    path.points = {{-1800, 0, 0}, {-600, 0, 0}, {0, 80, 0}, {600, 80, 0}, {1800, 0, 0}};
    SUBCASE("one-way traffic") { path.path_mode = 0; }
    SUBCASE("player patrol loop") {
        path.path_mode = 2;
        path.points.insert(path.points.end(), {{1800, 1200, 0}, {-1800, 1200, 0}});
    }
    map.entities.push_back(path);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, path.points.front()));
    Simulation sim(map, {});
    const ObjectId car{7};
    if (path.path_mode == 2) {
        sim.submit(cmd::SetOwner{car, PlayerId{1}});
    }
    sim.submit(cmd::FollowPath{car, "patrol"});
    float slowest = 1e9f;
    for (int i = 0; i < 20 * 15; ++i) {
        sim.tick();
        const float x = position_of(sim, car).x;
        if (x > 900) {
            break;
        }
        if (x > -900) {
            slowest = std::min(slowest, sim.world().mover(car)->speed);
        }
    }
    CHECK(position_of(sim, car).x > 900);
    CHECK(slowest > 300);
}

TEST_CASE("simulation: bird paths keep altitude across rising ground and preserve higher waypoints") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.kind = model::MapEntityKind::Path;
    path.name = "crossing";
    path.points = {{-600, 0, 0}, {600, 0, 0}, {1200, 0, 1520}};
    map.entities.push_back(path);
    for (unsigned y = 0; y < map.terrain.height; ++y)
        map.terrain.heights[y * map.terrain.width + 32] = 300;
    auto bird = placed(model::MapObjectKind::Person, 1, {-600, 0, 800});
    bird.path = path.name;
    bird.prototype = "actor";
    map.objects.push_back(bird);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 2, {0, 0, 300}));
    SimSetup setup;
    auto& animal = setup.units["actor"].person.emplace();
    animal.role = static_cast<int>(PersonRole::Animal);
    SUBCASE("crow") { animal.animal_role = 7; }
    SUBCASE("dove") { animal.animal_role = 8; }
    SUBCASE("seagull") { animal.animal_role = 9; }
    Simulation sim(map, setup);
    const ObjectId id{1};
    float lowest = 1e6f, sideways = 0;
    for (int i = 0; i < 1000 && !sim.world().mover(id)->actions.empty(); ++i) {
        sim.tick();
        const auto p = position_of(sim, id);
        lowest = std::min(lowest, p.z - sim.terrain_height(p.x, p.y));
        sideways = std::max(sideways, std::abs(p.y));
    }
    CHECK(lowest >= 799.99f);
    CHECK(sideways == 0);
    CHECK(position_of(sim, id) == path.points.back());
}

TEST_CASE("simulation: only flying animals gain clearance on a shared traffic path") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.kind = model::MapEntityKind::Path;
    path.name = "route";
    path.points = {{-400, 0, 0}, {400, 0, 0}};
    map.entities.push_back(path);
    model::MapEntity spawn;
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.reference = path.name;
    spawn.spawns = {{"actor", 1}};
    map.entities.push_back(spawn);
    SimSetup setup;
    setup.traffic = true;
    auto& animal = setup.units["actor"].person.emplace();
    animal.role = static_cast<int>(PersonRole::Animal);
    float expected = 0;
    SUBCASE("seagull") {
        animal.animal_role = 9;
        expected = 800;
    }
    SUBCASE("ground pigeon") { animal.animal_role = 11; }
    SUBCASE("person with an unrelated behaviour") {
        animal.role = static_cast<int>(PersonRole::Civilian);
        animal.animal_role = 9;
    }
    Simulation sim(map, setup);
    const auto id = sim.world().next_id();
    for (int tick = 0; tick < 40 && !sim.world().exists(id); ++tick) sim.tick();
    REQUIRE(sim.world().exists(id));
    CHECK(position_of(sim, id).z == expected);
    for (int tick = 0; tick < 20; ++tick) sim.tick();
    CHECK(position_of(sim, id).x > -400);
    CHECK(position_of(sim, id).z == expected);
}

TEST_CASE("simulation: placed objects follow their map path") {
    auto map = test::flat_map();
    model::MapEntity loop;
    loop.kind = model::MapEntityKind::Path;
    loop.name = "Walk_Loop";
    loop.points = {{0, 0, 0}, {400, 0, 0}, {400, 400, 0}, {0, 400, 0}};
    loop.path_mode = 2;
    map.entities.push_back(loop);
    model::MapEntity once = loop;
    once.name = "once";
    once.path_mode = 0;
    map.entities.push_back(once);
    auto walker = placed(model::MapObjectKind::Person, 5, {0, 0, 0});
    walker.path = "walk_loop";
    map.objects.push_back(walker);
    map.objects.push_back(placed(model::MapObjectKind::Person, 6, {0, 0, 0}));

    Simulation sim(map, {});
    const ObjectId a{5}, b{6};
    REQUIRE(sim.world().mover(a)->actions.size() == 1);
    CHECK(sim.world().mover(b)->actions.empty());
    sim.submit(cmd::FollowPath{b, "ONCE"});
    sim.submit(cmd::FollowPath{b, "missing", ActionInsert::Append});
    bool corners[4] = {};
    for (int i = 0; i < 20 * 40; ++i) {
        sim.tick();
        const Vec3 p = position_of(sim, a);
        for (std::size_t k = 0; k < 4; ++k) {
            corners[k] = corners[k] || distance_xy(p, loop.points[k]) < 10;
        }
    }
    CHECK(corners[0]);
    CHECK(corners[1]);
    CHECK(corners[2]);
    CHECK(corners[3]);
    CHECK(sim.world().mover(a)->actions.size() == 1); // a loop goes on
    CHECK(sim.world().mover(b)->actions.empty());     // "once" ended
    CHECK(distance_xy(position_of(sim, b), {0, 400, 0}) < 10);
}

TEST_CASE("simulation: spawn points make traffic that leaves at the end of its path") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.kind = model::MapEntityKind::Path;
    path.name = "Traffic_A";
    path.points = {{0, 0, 0}, {3000, 0, 0}};
    map.entities.push_back(path);
    model::MapEntity spawn;
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.name = "spawn_a";
    spawn.reference = "TRAFFIC_A";
    spawn.points = {{0, 0, 0}};
    spawn.spawn.kind = 1;
    spawn.spawn.interval = 2;
    spawn.spawn.limit = 2;
    spawn.spawns = {{"Mod:Units/Car.e4p", 1}, {"Mod:Units/Never.e4p", 0}};
    float expected = 500;
    SUBCASE("no speed") {}
    SUBCASE("town") {
        spawn.spawn.speed = 6;
        expected = 300;
    }
    SUBCASE("highway") {
        spawn.spawn.speed = 20;
        expected = 1000;
    }
    SUBCASE("negative speed") { spawn.spawn.speed = -1; }
    SUBCASE("non-finite speed") { spawn.spawn.speed = std::numeric_limits<float>::quiet_NaN(); }
    SUBCASE("outside the editor range") { spawn.spawn.speed = 101; }
    map.entities.push_back(spawn);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 7, {1500, 2000, 0})); // parked

    SimSetup setup;
    setup.traffic = true;
    setup.vehicle_sizes["mod:units/car.e4p"] = {600.0f, 250.0f};
    Simulation sim(map, setup);
    REQUIRE(sim.spawners() == 1);
    const Vec3 parked = position_of(sim, ObjectId{7});
    std::size_t spawned = 0, removed = 0, most = 0;
    std::vector<ObjectId> seen;
    for (int i = 0; i < 20 * 120; ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            if (const auto* s = std::get_if<event::Spawned>(&e)) {
                ++spawned;
                seen.push_back(s->object);
                const Mover* m = sim.world().mover(s->object);
                REQUIRE(m != nullptr);
                CHECK(m->params.length == doctest::Approx(600));
                CHECK(m->params.max_speed == expected);
                CHECK(m->default_max_speed == expected);
                CHECK(distance_xy(position_of(sim, s->object), {0, 0, 0}) < 1);
            }
            removed += std::holds_alternative<event::Removed>(e);
        }
        most = std::max(most, sim.traffic_alive());
    }
    CHECK(spawned >= 3);
    CHECK(removed >= 2);
    CHECK(most <= 2);
    CHECK(seen.front() != ObjectId{7});
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.spawned.size() == sim.traffic_alive());
    for (const auto& t : snap.spawned) {
        CHECK(t.prototype == "Mod:Units/Car.e4p");
    }
    // Parked vehicles never drive off, and are never removed.
    CHECK(sim.world().mover(ObjectId{7})->params.max_speed == 500);
    CHECK(sim.world().mover(ObjectId{7})->actions.empty());
    CHECK(distance_xy(position_of(sim, ObjectId{7}), parked) < 1);

    setup.traffic = false;
    Simulation quiet(map, setup);
    for (int i = 0; i < 20 * 30; ++i) {
        quiet.tick();
    }
    CHECK(quiet.traffic_alive() == 0);
}

TEST_CASE("simulation: traffic toggle and snapshot kind counts") {
    SimSetup setup;
    setup.traffic = true;
    Simulation sim(setup);
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "v.e4p", "v", {0, 0, 0}, 0, PlayerId{1}});
    sim.execute(cmd::Spawn{ObjectKind::Person, "p.e4p", "p", {10, 0, 0}, 0, PlayerId{1}});
    sim.execute(cmd::Spawn{ObjectKind::House, "h.e4p", "h", {20, 0, 0}, 0, PlayerId{0}});

    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.traffic_enabled == true);
    CHECK(snap.kind_counts[static_cast<std::size_t>(ObjectKind::Vehicle)] == 1);
    CHECK(snap.kind_counts[static_cast<std::size_t>(ObjectKind::Person)] == 1);
    CHECK(snap.kind_counts[static_cast<std::size_t>(ObjectKind::House)] == 1);
    CHECK(snap.kind_counts[static_cast<std::size_t>(ObjectKind::Object)] == 0);
    CHECK(snap.kind_counts[static_cast<std::size_t>(ObjectKind::OpenHouse)] == 0);

    // Players may not toggle traffic.
    sim.submit(CommandMessage{PlayerId{1}, cmd::SetTrafficEnabled{false}});
    sim.tick();
    sim.write_snapshot(snap);
    CHECK(snap.traffic_enabled == true);

    sim.submit(cmd::SetTrafficEnabled{false});
    sim.tick();
    sim.write_snapshot(snap);
    CHECK(snap.traffic_enabled == false);
}

TEST_CASE("simulation: traffic spawns see removals and earlier spawns in the same tick") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{0, 0, 0}, {1800, 0, 0}};
    map.entities.push_back(path);
    model::MapEntity spawn;
    spawn.name = "cars";
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.reference = path.name;
    spawn.spawn.active = false;
    spawn.spawn.kind = 1;
    spawn.spawns = {{"car", 1}};
    map.entities.push_back(spawn);
    map.entities.push_back(spawn);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 1, {1000, 0, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 2, {100, 0, 0}));
    SimSetup setup;
    setup.traffic = true;
    Simulation sim(map, setup);
    REQUIRE(sim.spawners() == 0);
    sim.execute(cmd::SetSpawnPointEnabled{"cars", true});
    REQUIRE(sim.spawners() == 2);
    sim.execute(cmd::DeleteOwner{ObjectId{1}});
    sim.tick();
    CHECK_FALSE(sim.world().exists(ObjectId{1}));
    CHECK(sim.traffic_alive() == 0); // car 2 still blocks both spawners after the erase
    sim.execute(cmd::Remove{ObjectId{2}});
    for (int i = 0; i < 25 && sim.traffic_alive() == 0; ++i) {
        sim.tick();
    }
    CHECK(sim.traffic_alive() == 1); // only one vehicle fits here
}

TEST_CASE("simulation: path deletion waits until every mover has taken its turn") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "exit";
    path.kind = model::MapEntityKind::Path;
    path.points = {{0, 0, 0}, {150, 0, 0}};
    path.path_mode = 0;
    map.entities.push_back(path);
    map.objects.push_back(placed(model::MapObjectKind::Person, 1, {}));
    map.objects.push_back(placed(model::MapObjectKind::Person, 2, {0, 1000, 0}));
    Simulation sim(map, {});
    sim.execute(cmd::SetPathOnFinishDeleteObject{0, true});
    sim.execute(cmd::FollowPath{ObjectId{1}, "exit"});
    sim.execute(cmd::Wait{ObjectId{2}, 60});
    float previous = 60;
    for (int i = 0; i < 200 && sim.world().exists(ObjectId{1}); ++i) {
        sim.tick();
        const auto* other = sim.world().mover(ObjectId{2});
        REQUIRE(other);
        REQUIRE_FALSE(other->actions.empty());
        CHECK(other->actions.front().value < previous);
        previous = other->actions.front().value;
    }
    CHECK_FALSE(sim.world().exists(ObjectId{1}));
    CHECK(count_events<event::Removed>(sim) == 1);
}

TEST_CASE("traffic control: special lights, a closure or an officer turn traffic onto the return lane") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1850, 0, 0}, {-1200, 0, 0}, {1800, 0, 0}};
    path.widths = {150, 150};
    map.entities.push_back(path);
    const ObjectId driver{1}, sign{2};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 1, {-1800, -150, 0}));
    bool officer = false, legacy = false, individual = false, sideways = false;
    bool veto = false;
    SUBCASE("script redirects one car on the path") { individual = true; }
    SUBCASE("special lights") { legacy = true; }
    SUBCASE("native closure") {}
    SUBCASE("police redirect") { officer = true; }
    SUBCASE("police redirect facing sideways") { officer = sideways = true; }
    SUBCASE("the mission refuses a police redirect") { officer = veto = true; }
    map.objects.push_back(placed(officer ? model::MapObjectKind::Person : model::MapObjectKind::Vehicle,
                                 2, {300, -150, 0}, officer ? (sideways ? kPi * 0.5f : kPi) : 0));
    Simulation sim(map, {});
    if (veto) {
        sim.set_mission_handler([&](const MissionCall& call) {
            if (call.kind != MissionCall::Kind::RedirectVehicle) return 0;
            CHECK(call.object == sign);
            CHECK(call.other == driver);
            return 1;
        });
        sim.execute(cmd::SetMissionActive{true});
    }
    if (officer) {
        cmd::PushOrder redirect;
        redirect.object = sign;
        redirect.kind = OrderKind::Redirect;
        sim.execute(redirect);
    } else if (individual) {
        sim.execute(cmd::FollowPath{driver, "road"});
        for (int i = 0; i < 80; ++i) sim.tick();
        cmd::PushOrder redirect;
        redirect.object = driver;
        redirect.kind = OrderKind::RedirectCar;
        redirect.insert = ActionInsert::NewList;
        sim.execute(redirect);
    } else if (legacy) {
        sim.execute(cmd::SetLight{sign, LightKind::Special, 1});
    } else {
        sim.execute(cmd::SetLightGroup{sign, "ta_closed", true});
    }
    if (!individual) sim.execute(cmd::FollowPath{driver, "road"});
    bool reached = false, turned = false;
    for (int tick = 0; tick < 500; ++tick) {
        const auto before = position_of(sim, driver);
        sim.tick();
        const auto p = position_of(sim, driver);
        REQUIRE(distance_xy(before, p) < 40);
        if (veto) {
            if (sim.mission_calls_made(MissionCall::Kind::RedirectVehicle) > 0) {
                for (int i = 0; i < 5; ++i) sim.tick();
                CHECK(sim.mission_calls_made(MissionCall::Kind::RedirectVehicle) == 1);
                CHECK_FALSE(sim.world().mover(driver)->redirect_source);
                CHECK_FALSE(sim.world().mover(driver)->stopped_by_roadblock);
                return;
            }
            continue;
        }
        REQUIRE(p.x < 100);
        reached |= p.x > -500;
        turned |= reached && p.x < -1000 && p.y > 110;
        if (sim.world().mover(driver)->actions.empty()) break;
    }
    CHECK_FALSE(veto);
    CHECK(turned);
    CHECK(sim.world().mover(driver)->path_direction == -1);
    CHECK(distance_xy(position_of(sim, driver), {-1850, 150, 0}) < 50);
}

TEST_CASE("traffic control: a late closure gives the lead car room in a packed queue around a bend") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-720, 1850, 0}, {-720, 600, 0}};
    for (int i = 3; i >= 0; --i) {
        const float angle = static_cast<float>(i) * kPi / 8;
        path.points.push_back({-120 - 600 * std::sin(angle), 600 - 600 * std::cos(angle), 0});
    }
    // The lead car must reverse past two path points before turning.
    path.points.insert(path.points.end(), {{600, 0, 0}, {660, 0, 0}, {1850, 0, 0}});
    path.widths.resize(path.points.size() - 1, 150);
    map.entities.push_back(path);
    SimSetup setup;
    setup.vehicle_sizes["car"] = {240, 110};
    setup.vehicle_sizes["van"] = {280, 120};
    const ObjectId sign{8};
    for (std::uint32_t i = 1; i <= 7; ++i) {
        const float angle = i <= 4 ? 0.f : static_cast<float>(i - 4) * 0.37f;
        const Vec3 at = i < 4 ? Vec3{700 - 280 * static_cast<float>(i - 1), -150, 0}
                              : Vec3{-120 - 750 * std::sin(angle), 600 - 750 * std::cos(angle), 0};
        auto car = placed(model::MapObjectKind::Vehicle, i, at, -angle);
        car.prototype = i == 2 ? "van" : "car";
        map.objects.push_back(car);
    }
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, sign.value, {960, -90, 0}));
    Simulation sim(map, setup);
    for (std::uint32_t i = 1; i <= 7; ++i) sim.execute(cmd::FollowPath{ObjectId{i}, "road"});
    for (int i = 0; i < 20; ++i) sim.tick();
    sim.execute(cmd::SetLight{sign, LightKind::Special, 1});
    const float tail_y = position_of(sim, ObjectId{7}).y;
    bool tail_backed_up = false;
    bool checked_exit = false;
    std::vector<Obstacle> cars;
    for (int tick = 0; tick < 1100; ++tick) {
        sim.tick();
        if (tick < 40) tail_backed_up |= position_of(sim, ObjectId{7}).y > tail_y + 50;
        const Mover* lead = sim.world().mover(ObjectId{1});
        REQUIRE(lead);
        if (!checked_exit && lead->path_direction < 0 && !lead->redirect_source) {
            REQUIRE(lead->next < lead->route.size());
            CHECK(lead->route[lead->next].position.x < position_of(sim, lead->id).x);
            checked_exit = true;
        }
        cars.clear();
        for (const Mover& m : sim.world().movers()) {
            const Vec3 p = position_of(sim, m.id);
            const Obstacle box{p.x, p.y, m.params.length / 2, m.params.width / 2, m.heading, 0, 150, m.id};
            for (const auto& other : cars) REQUIRE(overlap_depth(box, other) <= 0);
            cars.push_back(box);
        }
        REQUIRE(cars.size() == 8);
    }
    CHECK(tail_backed_up);
    CHECK(checked_exit);
    for (std::uint32_t i = 1; i <= 7; ++i) {
        CHECK(sim.world().mover(ObjectId{i})->path_direction == -1);
        CHECK(position_of(sim, ObjectId{i}).y > 100);
    }
}

TEST_CASE("traffic control: a boxed queue waits for room and releases on cancellation") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1850, 0, 0}, {1850, 0, 0}};
    path.widths = {150};
    map.entities.push_back(path);
    const ObjectId lead{3}, follower{2}, parked{1}, sign{4};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, parked.value, {-520, -150, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, follower.value, {-260, -150, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, lead.value, {0, -150, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, sign.value, {260, -90, 0}));
    Simulation sim(map, {});
    for (auto id : {lead, follower}) sim.execute(cmd::FollowPath{id, "road"});
    for (int i = 0; i < 20; ++i) sim.tick();
    sim.execute(cmd::SetLightGroup{sign, "ta_closed", true});
    for (int tick = 0; tick < 200; ++tick) {
        sim.tick();
        REQUIRE(position_of(sim, parked).x == -520);
        REQUIRE(position_of(sim, follower).x >= -280);
        REQUIRE(position_of(sim, lead).x == 0);
    }
    sim.execute(cmd::Remove{parked});
    for (int i = 0; i < 10; ++i) sim.tick();
    REQUIRE(position_of(sim, follower).x < -300);
    SUBCASE("cancel the closure while the follower is reversing") {
        sim.execute(cmd::SetLightGroup{sign, "ta_closed", false});
        sim.execute(cmd::Remove{sign});
        for (int i = 0; i < 140; ++i) sim.tick();
        CHECK(position_of(sim, follower).x > 500);
        CHECK(sim.world().mover(follower)->path_direction == 1);
    }
    SUBCASE("keep the closure in place") {
        for (int i = 0; i < 350; ++i) sim.tick();
        CHECK(position_of(sim, lead).x < -500);
        CHECK(position_of(sim, lead).y > 100);
        CHECK(position_of(sim, follower).y > 100);
    }
}

TEST_CASE("traffic control: arrows pass the sign on the indicated side then rejoin the path") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1850, 0, 0}, {-150, 0, 0}, {300, 0, 0}, {1850, 0, 0}};
    map.entities.push_back(path);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 1, {-1850, 0, 0}));
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 2, {}));
    const ObjectId driver{1}, sign{2};
    std::string group = "ta_left";
    SUBCASE("left") {}
    SUBCASE("light switched on at the back bumper") { map.objects.front().position.x = -310; }
    SUBCASE("right") { group = "ta_right"; }
    SUBCASE("center out with a blocked left side") {
        group = "ta_center";
        map.objects.push_back(placed(model::MapObjectKind::Vehicle, 3, {0, 180, 0}));
    }
    Simulation sim(map, {});
    sim.execute(cmd::SetLightGroup{sign, "ta_closed", true});
    sim.execute(cmd::SetLightGroup{sign, group, true});
    REQUIRE(sim.world().lights(sign).groups_on.size() == 1);
    sim.execute(cmd::FollowPath{driver, "road"});
    bool passed = false;
    for (int tick = 0; tick < 500; ++tick) {
        sim.tick();
        const auto p = position_of(sim, driver);
        if (std::abs(p.x) < 180) {
            REQUIRE((group == "ta_left" ? p.y : -p.y) > 110);
            passed = true;
        }
        if (sim.world().mover(driver)->actions.empty()) break;
    }
    CHECK(passed);
    CHECK(distance_xy(position_of(sim, driver), {1850, 0, 0}) < 50);
}

TEST_CASE("traffic control: an offscreen queue at a roadblock survives timeouts and retires when released") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1800, 0, 0}, {1400, 0, 0}};
    map.entities.push_back(path);
    model::MapEntity spawn;
    spawn.name = "cars";
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.reference = path.name;
    spawn.spawn.kind = 1;
    spawn.spawn.interval = 1;
    spawn.spawn.limit = 2;
    spawn.spawns = {{"car", 1}};
    map.entities.push_back(spawn);
    map.objects.push_back(placed(model::MapObjectKind::Person, 1, {1200, -100, 0}, kPi));
    SimSetup setup;
    setup.traffic = true;
    Simulation sim(map, setup);
    cmd::PushOrder halt;
    halt.object = ObjectId{1};
    halt.kind = OrderKind::Halt;
    halt.halt_type = 1; // vehicles
    halt.value = 500;
    sim.execute(halt);
    sim.submit({PlayerId{1}, cmd::ReportCamera{{50000, 0, 400}, {0, 0, -1}}});
    ObjectId first{};
    for (int i = 0; i < 20 * 60; ++i) {
        sim.tick();
        for (const Mover& m : sim.world().movers()) {
            if (!m.traffic) continue;
            if (!first) first = m.id;
            REQUIRE(position_of(sim, m.id).x <= 1160);
        }
        REQUIRE(count_events<event::Removed>(sim) == 0);
    }
    REQUIRE(sim.traffic_alive() == 2);
    REQUIRE(sim.world().mover(first));
    CHECK(sim.world().mover(first)->lod == LodTier::Coarse);
    CHECK(position_of(sim, first).x > 500);
    SUBCASE("clear the roadblock") {
        sim.execute(cmd::ClearActions{ObjectId{1}});
        for (int i = 0; i < 200 && sim.world().exists(first); ++i) sim.tick();
        CHECK_FALSE(sim.world().exists(first));
        CHECK(sim.stats().traffic_arrived == 1);
    }
    SUBCASE("turn both waiting cars back towards the spawn end") {
        sim.execute(cmd::SetSpawnPointEnabled{"cars", false});
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "barrier", {1400, 0, 0}, 0, kNoPlayer});
        const ObjectId barrier = sim.world().find_by_name("barrier");
        REQUIRE(barrier);
        sim.execute(cmd::SetLight{barrier, LightKind::Special, 1});
        sim.execute(cmd::ClearActions{ObjectId{1}});
        bool returning = false;
        std::uint32_t arrivals = 0;
        for (int i = 0; i < 600 && sim.traffic_alive(); ++i) {
            sim.tick();
            arrivals += sim.stats().traffic_arrived;
            if (sim.world().exists(first)) returning |= position_of(sim, first).x < -1000;
        }
        CHECK(returning);
        CHECK(sim.traffic_alive() == 0);
        CHECK(arrivals == 2);
    }
    SUBCASE("cancel the path") {
        sim.execute(cmd::ClearActions{first});
        sim.tick();
        CHECK(sim.world().exists(first));
    }
}

TEST_CASE("traffic: stuck NPC vehicles are removed unless held by a roadblock") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1800, 0, 0}, {-1800, 2500, 0}};
    map.entities.push_back(path);
    model::MapEntity spawn;
    spawn.name = "cars";
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.reference = path.name;
    spawn.spawn.kind = 1;
    spawn.spawn.interval = 1;
    spawn.spawn.limit = 1;
    spawn.spawns = {{"car", 1}};
    map.entities.push_back(spawn);
    bool expect_removed = true;
    bool roadblock = false;
    SUBCASE("a deliberately slow stream still makes progress") {
        map.entities.back().spawn.speed = 0.5f;
        expect_removed = false;
    }
    SUBCASE("water across the path") {
        test::set_area(map, 0, 160, 255, 175, 253);
    }
    SUBCASE("a parked vehicle across the path") {
        map.objects.push_back(placed(model::MapObjectKind::Vehicle, 1, {-1800, 1800, 0}, 0));
    }
    SUBCASE("a police roadblock across the path") {
        expect_removed = false;
        roadblock = true;
        map.objects.push_back(placed(model::MapObjectKind::Person, 1, {-1800, 1800, 0}, -kPi / 2));
    }
    SimSetup setup;
    setup.traffic = true;
    Simulation sim(map, setup);
    if (roadblock) {
        cmd::PushOrder halt;
        halt.object = ObjectId{1};
        halt.kind = OrderKind::Halt;
        halt.halt_type = 1; // vehicles
        halt.value = 500;
        sim.execute(halt);
    }
    std::size_t removed = 0;
    std::uint32_t stuck_count = 0;
    for (int i = 0; i < 20 * 90; ++i) {
        sim.tick();
        removed += count_events<event::Removed>(sim);
        stuck_count += sim.stats().traffic_stuck;
    }
    CHECK((removed > 0) == expect_removed);
    CHECK((stuck_count > 0) == expect_removed);
}

TEST_CASE("traffic: a stuck placed unnamed NPC vehicle is removed while a named one stays") {
    auto map = test::flat_map();
    model::MapEntity path;
    path.name = "road";
    path.kind = model::MapEntityKind::Path;
    path.points = {{-1800, 0, 0}, {-1800, 2500, 0}};
    map.entities.push_back(path);
    auto npc = placed(model::MapObjectKind::Vehicle, 1, {-1800, 0, 0}, kPi / 2);
    bool named = false;
    SUBCASE("unnamed") {}
    SUBCASE("named") {
        named = true;
        npc.name = "mission_car";
    }
    map.objects.push_back(npc);
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 2, {-1800, 1200, 0}, 0));
    Simulation sim(map, {});
    const auto passenger = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "passenger", {-1800, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::AddPassenger{ObjectId{1}, passenger});
    REQUIRE(sim.world().mover(passenger)->vehicle == ObjectId{1});
    sim.execute(cmd::FollowPath{ObjectId{1}, "road"});
    std::size_t removed = 0;
    for (int i = 0; i < 20 * 90; ++i) {
        sim.tick();
        removed += count_events<event::Removed>(sim);
        if (i == 20 * 40) CHECK(removed == 0);
    }
    CHECK(removed == (named ? 0u : 2u)); // the car and who was in it
    CHECK(sim.world().exists(ObjectId{1}) == named);
    CHECK(sim.world().exists(passenger) == named);
}

TEST_CASE("traffic: a named map car on a spawn route is not traffic and stays at the path end") {
    auto map = test::flat_map();
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "through";
    path.points = {{-1900, 0, 0}, {2000, 0, 0}};
    auto& source = map.entities.emplace_back();
    source.kind = model::MapEntityKind::SpawnPoint;
    source.reference = "through";
    source.spawn.kind = 1;
    source.spawn.speed = 6;
    source.spawns = {{"car", 1}};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 1, {-1100, 0, 0}));
    map.objects.back().path = "through";
    map.objects.back().name = "mission_car";
    Simulation sim(map, {});
    CHECK((sim.world().flags(sim.world().slot(ObjectId{1})) & kTraffic) == 0);
    CHECK(sim.world().mover(ObjectId{1})->params.max_speed == 500);
    REQUIRE(run_until_idle(sim, ObjectId{1}, 40));
    for (int i = 0; i < 20; ++i) sim.tick();
    CHECK(sim.world().exists(ObjectId{1}));
}

TEST_CASE("traffic: a map car on a spawn route waits once for a scripted stop and retires at the exit") {
    auto map = test::flat_map();
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "through";
    path.points = {{-1900, 0, 0}, {2000, 0, 0}};
    auto& source = map.entities.emplace_back();
    source.kind = model::MapEntityKind::SpawnPoint;
    source.reference = "through";
    source.spawn.kind = 1;
    source.spawn.speed = 6;
    source.spawns = {{"car", 1}};
    auto& gate = map.entities.emplace_back();
    gate.kind = model::MapEntityKind::VirtualObject;
    gate.reference = "closed";
    gate.area.emplace().points = {{0, -200, 0}, {128, -200, 0}, {128, 200, 0}, {0, 200, 0}};
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 1, {-1100, 0, 0}));
    map.objects.back().path = "through";
    map.objects.push_back(placed(model::MapObjectKind::Vehicle, 2, {-1100, 600, 0}));
    model::TerrainTypes types;
    auto& closed = types.types.emplace_back();
    closed.name = "closed";
    closed.speed[static_cast<std::size_t>(MoverClass::Car)] = 1;
    types.types.emplace_back().name = "open";
    types.types.back().speed.fill(1);
    SimSetup setup;
    setup.terrain_types = &types;
    Simulation sim(map, setup);
    const ObjectId car{1};
    CHECK(sim.world().mover(car)->params.max_speed == 300);
    sim.execute(cmd::SetMaxSpeed{car, 400});
    CHECK(sim.world().mover(car)->params.max_speed == 400);
    sim.execute(cmd::SetMaxSpeed{car, 0});
    CHECK(sim.world().mover(car)->params.max_speed == 300);
    int calls = 0;
    bool ignore = false;
    SUBCASE("the script reopens the lane") {}
    SUBCASE("the script allows this car through") { ignore = true; }
    sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind != MissionCall::Kind::CheckMoveCollision) return 0;
        CHECK(call.object == car);
        CHECK(call.params[0] == 1);
        ++calls;
        return ignore ? 1 : 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    CHECK(snapshot.spawned.empty());
    for (int i = 0; i < 140; ++i) sim.tick();
    REQUIRE(calls == 1);
    if (!ignore) {
        REQUIRE(sim.world().exists(car));
        CHECK(position_of(sim, car).x < 0);
        sim.execute(cmd::SetAreaTerrain{0, "open"});
    }
    for (int i = 0; i < 200 && sim.world().exists(car); ++i) sim.tick();
    CHECK_FALSE(sim.world().exists(car));
    CHECK(sim.world().exists(ObjectId{2}));
    CHECK(calls == 1);
}

TEST_CASE("traffic: a mutual deadlock clears one civilian and lets the other finish") {
    auto map = test::flat_map();
    for (int i = 0; i < 2; ++i) {
        const float side = i == 0 ? 1.f : -1.f;
        auto& path = map.entities.emplace_back();
        path.kind = model::MapEntityKind::Path;
        path.name = std::to_string(i);
        path.points = {{-1800 * side, 0, 0}, {1800 * side, 0, 0}};
        auto& source = map.entities.emplace_back();
        source.kind = model::MapEntityKind::SpawnPoint;
        source.reference = std::to_string(i);
        source.spawn.kind = 1;
        source.spawns = {{"car", 1}};
        auto& car = map.objects.emplace_back(placed(model::MapObjectKind::Vehicle,
                                                    static_cast<std::uint32_t>(i + 1),
                                                    {-135 * side, 0, 0}, i == 0 ? 0.f : 3.141593f));
        car.path = std::to_string(i);
    }
    Simulation sim(map, {});
    std::uint32_t stuck = 0, arrived = 0;
    for (int i = 0; i < 500; ++i) {
        sim.tick();
        if (i == 100) CHECK(sim.traffic_alive() == 2);
        stuck += sim.stats().traffic_stuck;
        arrived += sim.stats().traffic_arrived;
    }
    CHECK(stuck == 1);
    CHECK(arrived == 1);
}
