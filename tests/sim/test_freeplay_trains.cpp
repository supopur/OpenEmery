#include "oe/sim/simulation.hpp"

#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

using namespace oe;
using namespace oe::sim;

namespace {
model::Map train_map() {
    auto map = test::flat_map();
    auto& line = map.entities.emplace_back();
    line.kind = model::MapEntityKind::Path;
    line.name = "Train1";
    line.points = {{0, 0, 0}, {1500, 0, 0}};
    for (unsigned i = 1; i <= 3; ++i) {
        auto& car = map.objects.emplace_back();
        car.id = i;
        car.kind = model::MapObjectKind::Vehicle;
        car.name = "train1";
        car.position = {0, 100, 0};
    }
    return map;
}

SimSetup train_setup(float cycle) {
    SimSetup setup;
    setup.freeplay = true;
    setup.freeplay_params.emplace().train_cycle = cycle;
    return setup;
}
} // namespace

TEST_CASE("sim freeplay: automatic trains wait after arrival and reuse their cars") {
    Simulation sim(train_map(), train_setup(.5f));
    sim.execute(cmd::SetEventFrequency{0});
    const ObjectId lead{1}, rear{3};
    auto at = [&](ObjectId car) { return sim.world().position(sim.world().slot(car)); };
    const auto* engine = sim.world().mover(lead);
    REQUIRE(engine);
    CHECK(engine->params.mover_class == MoverClass::TrackVehicle);
    CHECK(at(lead).x == -8000);
    for (int trip = 0; trip < 2; ++trip) {
        for (int i = 0; i < 10; ++i) sim.tick();
        CHECK(engine->actions.empty());
        sim.tick();
        REQUIRE(engine->actions.size() == 1);
        CHECK(engine->actions.front().assigned_track);
        REQUIRE(engine->waggons.size() == 2);
        CHECK(engine->waggons.back() == rear);
        sim.tick();
        CHECK(at(lead).x == doctest::Approx(75));
        CHECK(at(rear).x < at(lead).x);
        CHECK(at(rear).y == 0);
        for (int i = 0; i < 100 && !engine->actions.empty(); ++i) sim.tick();
        REQUIRE(engine->actions.empty());
        CHECK(at(lead).x == doctest::Approx(6500));
        CHECK(at(rear).x > 1500);
        CHECK(sim.freeplay_events().empty());
    }
}

TEST_CASE("sim freeplay: trains require a matching open track and free play") {
    auto map = train_map();
    auto setup = train_setup(0);
    SUBCASE("campaign") { setup.freeplay = false; }
    SUBCASE("different number") { map.entities.back().name = "train2"; }
    SUBCASE("incomplete path") { map.entities.back().points.resize(1); }
    SUBCASE("loop") { map.entities.back().path_mode = 2; }
    Simulation sim(map, setup);
    sim.tick();
    const auto* car = sim.world().mover(ObjectId{1});
    REQUIRE(car);
    CHECK(car->params.mover_class != MoverClass::TrackVehicle);
    CHECK(car->actions.empty());
    CHECK(sim.world().position(car->slot).y == 100);
}

namespace {
model::Map crossing_map() {
    auto map = train_map();
    auto prop = [&](unsigned id, const char* name, float y) {
        auto& object = map.objects.emplace_back();
        object.name = name;
        object.id = id;
        object.position = {600, y, 0};
    };
    prop(4, "RailGate_a2_1", 500);
    map.objects.back().object_flags = 8;
    prop(5, "railgate_b2_1", -500);
    prop(6, "RailGateLight_a2_1", 600);
    prop(7, "railgatelight_b2_1", -600);
    prop(8, "railgate_a2_2", 1500);
    auto area = [&](const char* name, float y, model::MapEntityKind kind) {
        auto& e = map.entities.emplace_back();
        e.name = name;
        e.kind = kind;
        e.reference = "Road";
        e.area.emplace().points = {{400, y - 70, 0}, {800, y - 70, 0},
                                   {800, y + 70, 0}, {400, y + 70, 0}};
    };
    area("Railgatearea_a2_1", 500, model::MapEntityKind::VirtualObject);
    area("railgatearea_b2_1", -500, model::MapEntityKind::VirtualObject);
    area("railtrigger_2_1", 800, model::MapEntityKind::Trigger);
    return map;
}

SimSetup failure_setup(float cycle) {
    auto setup = train_setup(cycle);
    auto& fp = *setup.freeplay_params;
    fp.initial_event_wait_duration = 0;
    auto& def = fp.events.emplace_back();
    def.name = "EFPEventRailwayCrossingFailure";
    def.supervisor_start = "warning";
    def.enabled = true;
    def.worth = 17;
    def.average_frequency = 100000;
    return setup;
}
} // namespace

TEST_CASE("sim freeplay: railway crossing failure marks both arms until either is used") {
    const ObjectId a{4}, b{5}, lamp_a{6}, lamp_b{7};
    Simulation sim(crossing_map(), failure_setup(1));
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    const auto call = sim.freeplay_events().front();
    CHECK(call.target == a);
    CHECK(call.key == "warning");
    CHECK(call.position == sim.world().position(sim.world().slot(a)));
    CHECK(sim.object_flags(a) == 12);
    CHECK(sim.object_flags(b) == 4);
    CHECK(sim.object_flags(ObjectId{8}) == 0);
    sim.execute(cmd::SetEventFrequency{0});
    for (int i = 0; i < 30; ++i) sim.tick();
    CHECK(sim.world().lights(lamp_a).traffic == 2);
    CHECK(sim.world().lights(lamp_b).traffic == 2);
    CHECK(sim.world().anim_state(a).animation == "Opened");
    CHECK(sim.world().anim_state(b).animation == "Opened");
    SUBCASE("interruption leaves both arms available and a complete use on B earns the reward") {
        const auto engineer = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "engineer", {600, -500, 0}, 0, kHostPlayer});
        cmd::PushOrder use;
        use.object = engineer;
        use.kind = OrderKind::Use;
        use.target = b;
        sim.execute(use);
        sim.tick();
        CHECK(sim.world().mover(engineer)->actions.empty());
        sim.execute(cmd::SetEquipment{engineer, model::kEquipThwCase});
        sim.execute(use);
        for (int i = 0; i < 50; ++i) sim.tick();
        sim.execute(cmd::ClearActions{engineer});
        CHECK(sim.object_flags(a) == 12);
        sim.execute(use);
        for (int i = 0; i < 195; ++i) sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        for (int i = 0; i < 10 && !sim.freeplay_events().empty(); ++i) sim.tick();
        CHECK(sim.freeplay_score() == 17);
    }
    SUBCASE("external closure restores both arms and lights") {
        sim.execute(cmd::FinishFreeplayEvent{call.id, false, 0});
        CHECK(sim.freeplay_score() == 0);
    }
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.object_flags(a) == 8);
    CHECK(sim.object_flags(b) == 0);
    CHECK(sim.world().lights(lamp_a).traffic == 0);
    CHECK(sim.world().lights(lamp_b).traffic == 0);
}

TEST_CASE("sim freeplay: crossing gates wait for clear areas and reopen when the train leaves") {
    Simulation sim(crossing_map(), failure_setup(0));
    const auto person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "walker", {600, 500, 0}, 0, kNoPlayer});
    const ObjectId a{4}, b{5};
    CHECK_FALSE(sim.is_trigger_active("railtrigger_2_1"));
    for (int i = 0; i < 10; ++i) sim.tick();
    CHECK(sim.is_trigger_active("railtrigger_2_1"));
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.world().lights(ObjectId{6}).traffic == 3);
    CHECK(sim.world().lights(ObjectId{7}).traffic == 3);
    CHECK(sim.world().anim_state(a).animation == "Opened");
    CHECK(sim.world().anim_state(b).animation == "Close");
    sim.execute(cmd::SetPosition{person, {100, 1200, 0}});
    for (int i = 0; i < 10; ++i) sim.tick();
    CHECK(sim.world().anim_state(a).animation == "Close");
    sim.execute(cmd::SetEventFrequency{0});
    for (int i = 0; i < 90 && sim.is_trigger_active("railtrigger_2_1"); ++i) sim.tick();
    CHECK_FALSE(sim.is_trigger_active("railtrigger_2_1"));
    CHECK(sim.world().lights(ObjectId{6}).traffic == 0);
    CHECK(sim.world().lights(ObjectId{7}).traffic == 0);
    CHECK(sim.world().anim_state(a).animation == "Open");
    CHECK(sim.world().anim_state(b).animation == "Open");
}

TEST_CASE("sim freeplay: ending the challenge lets a running train clear both gates") {
    Simulation sim(crossing_map(), failure_setup(0));
    for (int i = 0; i < 10; ++i) sim.tick();
    REQUIRE(sim.is_trigger_active("railtrigger_2_1"));
    sim.execute(cmd::EndFreeplay{});
    for (int i = 0; i < 120; ++i) sim.tick();
    CHECK_FALSE(sim.is_trigger_active("railtrigger_2_1"));
    CHECK(sim.world().anim_state(ObjectId{4}).animation == "Open");
    CHECK(sim.world().anim_state(ObjectId{5}).animation == "Open");
}

TEST_CASE("sim freeplay: a long train can depart after losing the original lead") {
    auto map = train_map();
    for (unsigned id = 4; id <= 13; ++id) {
        auto car = map.objects.front();
        car.id = id;
        map.objects.push_back(car);
    }
    Simulation sim(map, train_setup(.5f));
    sim.execute(cmd::Remove{ObjectId{1}});
    for (int i = 0; i < 12; ++i) sim.tick();
    const auto* lead = sim.world().mover(ObjectId{2});
    REQUIRE(lead);
    CHECK_FALSE(lead->actions.empty());
    CHECK(lead->waggons.size() == 11);
}

TEST_CASE("sim freeplay: railway crossing failure cannot target an unmatched pair") {
    auto map = crossing_map();
    map.objects[4].name = "railgate_b3_1";
    Simulation sim(map, failure_setup(240));
    for (int i = 0; i < 10; ++i) sim.tick();
    CHECK(sim.freeplay_tasks().empty());
    CHECK(sim.object_flags(ObjectId{4}) == 8);
}

TEST_CASE("sim freeplay: a closed rail gate blocks road traffic and holds pedestrians until the train clears") {
    auto map = crossing_map();
    auto& road = map.entities.emplace_back();
    road.kind = model::MapEntityKind::Path;
    road.name = "road";
    road.points = {{600, 1700, 0}, {600, -1700, 0}};
    auto& walk = map.entities.emplace_back();
    walk.kind = model::MapEntityKind::Path;
    walk.name = "walk";
    walk.points = {{450, 800, 0}, {450, -1500, 0}};
    auto setup = train_setup(2);
    model::TerrainTypes types;
    types.types.emplace_back().name = "Barricade";
    types.types.emplace_back().name = "Road";
    types.types.back().speed.fill(1);
    setup.terrain_types = &types;
    Simulation sim(map, setup);
    for (int i = 0; i < 50; ++i) sim.tick();
    CHECK_FALSE(sim.grid().passable(MoverClass::Car, 600, 500));
    REQUIRE(sim.sounds().size() == 4);
    CHECK(sim.sounds()[0].position.y == 500);
    CHECK(sim.sounds()[2].position.y == -500);
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "traffic", {600, 1700, 0}, -kPi / 2, kNoPlayer});
    const auto walker = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "walker", {450, 800, 0}, -kPi / 2, kNoPlayer});
    sim.execute(cmd::FollowPath{walker, "walk", ActionInsert::NewList});
    sim.execute(cmd::FollowPath{car, "road", ActionInsert::NewList});
    const auto officer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "officer", {750, 680, 0}, -kPi / 2, kHostPlayer});
    sim.execute(cmd::MoveTo{officer, {750, -900, 0}});
    auto y = [&](ObjectId id) { return sim.world().position(sim.world().slot(id)).y; };
    for (int i = 0; i < 70; ++i) sim.tick();
    CHECK(y(walker) == 800);
    // Emergency crews are not held: the officer is already through the closed gate.
    CHECK(y(officer) < 430);
    CHECK_FALSE(sim.world().mover(officer)->actions.empty());
    CHECK(y(car) >= 570);
    CHECK(y(car) < 1500);
    for (int i = 0; i < 40; ++i) sim.tick();
    CHECK(sim.grid().passable(MoverClass::Car, 600, 500));
    CHECK(y(walker) < 800);
    CHECK(y(officer) < 500);
    CHECK(y(car) < 500);
}

TEST_CASE("sim freeplay: passing trains hit road users at track height even behind the locomotive") {
    Simulation sim(crossing_map(), failure_setup(.1f));
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0});
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "car", {600, 0, 0}, 0, kNoPlayer});
    const auto bridge = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "above", {600, 0, 400}, 0, kNoPlayer});
    for (int i = 0; i < 16; ++i) sim.tick();
    CHECK(sim.fire().destroyed(car));
    CHECK(bool(sim.object_flags(car) & 16));
    CHECK_FALSE(sim.fire().exploded(car));
    CHECK_FALSE(sim.persons().find(bridge)->injured);
    const ObjectId tail{3};
    const auto at = sim.world().position(sim.world().slot(tail));
    const auto person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "pedestrian", at + Vec3{75, 0, 0}, 0, kNoPlayer});
    sim.tick();
    const auto* victim = sim.persons().find(person);
    REQUIRE(victim);
    CHECK(victim->injured);
    CHECK(victim->reason == InjuryReason::Energy);
    CHECK(victim->life == doctest::Approx(100));
    CHECK(victim->injured_drain == 5);
    sim.tick();
    CHECK(victim->life < 100);
    CHECK_FALSE(sim.fire().destroyed(tail));
    CHECK(sim.freeplay_events().size() == 1);
}

TEST_CASE("sim freeplay: an injured traffic pedestrian remains visible for rescue after a train strike") {
    auto map = train_map();
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "footpath";
    path.points = {{150, 0, 0}, {1800, 0, 0}};
    auto& spawn = map.entities.emplace_back();
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.reference = "footpath";
    spawn.spawn.interval = 1;
    spawn.spawn.limit = 1;
    spawn.spawns = {{"walker", 1}};
    auto setup = train_setup(1);
    setup.traffic = true;
    Simulation sim(map, setup);
    for (int i = 0; i < 20 && !sim.traffic_alive(); ++i) sim.tick();
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    REQUIRE(snapshot.spawned.size() == 1);
    const auto id = snapshot.spawned.front().id;
    sim.execute(cmd::SetSpawnPointEnabled{spawn.name, false});
    for (int i = 0; i < 35; ++i) sim.tick();
    REQUIRE(sim.world().exists(id));
    CHECK(sim.persons().find(id)->injured);
    CHECK_FALSE(sim.world().mover(id)->traffic);
    sim.write_snapshot(snapshot);
    REQUIRE(snapshot.spawned.size() == 1);
    CHECK(snapshot.spawned.front().id == id);
    CHECK(snapshot.spawned.front().prototype == "walker");
}

TEST_CASE("sim freeplay: overlapping gate closures preserve the terrain below") {
    model::TerrainTypes types;
    types.types.emplace_back().name = "Barricade";
    types.types.emplace_back().name = "Road";
    types.types.back().speed.fill(1);
    auto grid = NavGrid::build(test::flat_map(), {64, &types});
    const Vec3 area[] = {{300, 300, 0}, {900, 300, 0}, {900, 900, 0}, {300, 900, 0}};
    const auto cell = grid.cell_at(600, 500);
    REQUIRE(cell);
    const auto before = grid.type_of_cell(*cell);
    const auto car = MoverClass::Car;
    REQUIRE(grid.passable(car, 600, 500));
    grid.set_rail_gate(area, true);
    grid.set_rail_gate(area, true);
    CHECK_FALSE(grid.passable(car, 600, 500));
    CHECK(grid.type_of_cell(*cell) == before);
    CHECK(grid.terrain_passable(car, 600, 500));
    grid.set_rail_gate(area, false);
    CHECK_FALSE(grid.passable(car, 600, 500));
    grid.set_rail_gate(area, false);
    CHECK(grid.passable(car, 600, 500));
    grid.set_rail_gate(area, true);
    REQUIRE(grid.set_area_terrain(area, "Barricade"));
    grid.set_rail_gate(area, false);
    CHECK_FALSE(grid.passable(car, 600, 500));
}
