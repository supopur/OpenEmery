// Areas, paths and spawners made while the game runs (runtime_map.cpp).
#include "sim_test_maps.hpp"

#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <cstddef>
#include <variant>

using namespace oe;
using namespace oe::sim;

TEST_CASE("runtime map: a made area closes the ground and gives it back when removed") {
    auto map = test::flat_map();
    auto& own = map.entities.emplace_back();
    own.kind = model::MapEntityKind::VirtualObject;
    own.name = "Gate";
    own.area.emplace().points = {{-100, -100, 0}, {100, -100, 0}, {100, 100, 0}, {-100, 100, 0}};
    model::TerrainTypes types;
    types.types.emplace_back().name = "Closed";
    types.types.emplace_back().name = "Open";
    types.types.back().speed.fill(1);
    SimSetup setup;
    setup.terrain_types = &types;
    Simulation sim(map, setup);
    const auto walkable = [&] { return sim.grid().passable(MoverClass::Squad, 0, 0); };

    sim.execute(cmd::CreateArea{"gate", true, {}, {}, 100}); // the map's name
    sim.execute(cmd::CreateArea{"cordon", true, {}, {}, -1});
    CHECK(sim.num_virtual_objects() == 1);
    sim.execute(cmd::RemoveArea{"Gate"});
    CHECK(sim.has_virtual_object("Gate"));

    sim.execute(cmd::CreateArea{"cordon", false, {-200, -200, 0}, {200, 200, 0}, 0});
    REQUIRE(sim.num_virtual_objects() == 2);
    CHECK(sim.has_virtual_object("CORDON"));
    CHECK(sim.is_in_virtual_object(1, {10, 10, 0}));
    CHECK(walkable());
    sim.execute(cmd::SetAreaTerrain{1, "Closed"});
    CHECK_FALSE(walkable());
    // A change to the map's area under it shows only once the made one is gone.
    sim.execute(cmd::SetAreaTerrain{0, "Open"});
    CHECK_FALSE(walkable());
    sim.tick();

    sim.execute(cmd::RemoveArea{"cordon"});
    CHECK(walkable());
    CHECK_FALSE(sim.has_virtual_object("cordon"));
    CHECK_FALSE(sim.virtual_object_alive(1));
    CHECK(sim.virtual_object_name(1).empty());
    sim.execute(cmd::CreateArea{"cordon", true, {1000, 0, 0}, {}, 50});
    CHECK(sim.num_virtual_objects() == 3); // the dead index stays dead
    CHECK_FALSE(sim.virtual_object_alive(1));
    sim.tick();
}

TEST_CASE("runtime map: a made path is followed until it is removed") {
    Simulation sim(test::flat_map(), {});
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "walker", {}, 0, kNoPlayer});
    const ObjectId id = sim.world().find_by_name("walker");
    sim.execute(cmd::CreatePath{"beat"});
    sim.execute(cmd::AddPathPoint{"beat", {0, 0, 0}});
    sim.execute(cmd::FollowPath{id, "beat"}); // one point is no path yet
    sim.tick();
    CHECK(sim.world().mover(id)->actions.empty());
    sim.execute(cmd::AddPathPoint{"beat", {800, 0, 0}});
    sim.execute(cmd::SetPathLoop{"beat", true});
    REQUIRE(sim.find_map_path("BEAT") != nullptr);
    CHECK(sim.find_map_path("beat")->mode == 2);
    sim.execute(cmd::FollowPath{id, "beat"});
    sim.tick();
    REQUIRE(sim.world().mover(id)->actions.size() == 1);
    sim.execute(cmd::RemovePath{"beat"});
    CHECK(sim.world().mover(id)->actions.empty());
    CHECK(sim.find_map_path("beat") == nullptr);
    CHECK(sim.paths().size() == 1);
    sim.tick();
}

TEST_CASE("runtime map: a made spawner makes vehicles up to its limit without npc traffic") {
    SimSetup setup;
    setup.units["car.e4p"].mover_class = MoverClass::Car;
    setup.units["man.e4p"].mover_class = MoverClass::Civilian;
    Simulation sim(test::flat_map(), setup);
    sim.execute(cmd::CreateSpawner{"cars", "beat", 1, 1}); // no such path
    CHECK(sim.num_spawn_points() == 0);
    sim.execute(cmd::CreatePath{"beat"});
    for (const Vec3 point : {Vec3{-1500, -1500, 0}, Vec3{1500, -1500, 0}, Vec3{1500, 1500, 0}, Vec3{-1500, 1500, 0}}) {
        sim.execute(cmd::AddPathPoint{"beat", point});
    }
    sim.execute(cmd::SetPathLoop{"beat", true}); // nothing leaves, so the limit holds
    sim.execute(cmd::CreateSpawner{"cars", "beat", 1, 2});
    REQUIRE(sim.num_spawn_points() == 1);
    sim.tick(); // nothing to spawn yet
    sim.execute(cmd::AddSpawnPrototype{"cars", "car.e4p", 1});
    sim.execute(cmd::AddSpawnPrototype{"cars", "man.e4p", 1}); // people in a vehicle spawner
    sim.execute(cmd::AddSpawnPrototype{"cars", "nothing.e4p", 1});
    std::size_t spawned = 0;
    for (int i = 0; i < 20 * 30; ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            if (const auto* s = std::get_if<event::Spawned>(&e)) {
                ++spawned;
                CHECK(sim.world().prototype(sim.world().slot(s->object)) == "car.e4p");
            }
        }
    }
    CHECK(spawned == 2);

    sim.execute(cmd::RemovePath{"beat"}); // in use
    CHECK(sim.find_map_path("beat") != nullptr);
    sim.execute(cmd::SetSpawnerLimit{"cars", 3});
    sim.execute(cmd::SetSpawnerInterval{"cars", 0});
    REQUIRE(sim.spawner_state("cars"));
    CHECK(sim.spawner_state("cars")->limit == 3);
    CHECK(sim.spawner_state("cars")->interval == doctest::Approx(1));
    sim.execute(cmd::RemoveSpawner{"cars"});
    CHECK_FALSE(sim.spawner_state("cars"));
    CHECK_FALSE(sim.spawn_point_alive(0));
    sim.execute(cmd::RemovePath{"beat"});
    CHECK(sim.find_map_path("beat") == nullptr);
    for (int i = 0; i < 40; ++i) {
        sim.tick();
    }
}
