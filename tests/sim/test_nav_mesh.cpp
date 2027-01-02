#include "oe/sim/nav_mesh.hpp"

#include "../../src/sim/src/nav_mesh_coordinates.hpp"
#include "oe/sim/nav_grid.hpp"
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <utility>

TEST_CASE("nav_mesh constructs empty and transfers ownership on move") {
    oe::sim::NavMesh mesh;
    CHECK(mesh.empty());

    oe::sim::NavMesh moved(std::move(mesh));
    CHECK(moved.empty());
    CHECK(mesh.empty());

    oe::sim::NavMesh assigned;
    assigned = std::move(moved);
    CHECK(assigned.empty());
    CHECK(moved.empty());
}

namespace {
using oe::sim::NavGrid;
using oe::sim::NavMesh;

oe::model::Map flat_map() {
    oe::model::Map map;
    map.terrain = {17, 9, 128, {-1024, -256}, std::vector<float>(17 * 9, -32)};
    map.cell_grid.resize(256 * 256);
    return map;
}

void street(oe::model::Map& map, oe::Vec3 a, oe::Vec3 b) {
    auto& e = map.entities.emplace_back();
    e.kind = oe::model::MapEntityKind::Street;
    e.points = {a, b};
    e.widths = {48};
}
} // namespace

TEST_CASE("nav_mesh rotates world coordinates to Y up and back") {
    const oe::Vec3 world{-13.5f, 27, -42};
    const auto point = oe::sim::detail::to_recast(world);
    CHECK(point[0] == world.x);
    CHECK(point[1] == world.z);
    CHECK(point[2] == -world.y);
    CHECK(oe::sim::detail::from_recast(point.data()) == world);
}

TEST_CASE("nav_mesh flat land covers both tiles and their shared edge") {
    auto mesh = NavMesh::build(flat_map());
    REQUIRE_FALSE(mesh.empty());
    CHECK(mesh.tile_count() == 2);
    for (float x : {-512.f, -1.f, 0.f, 1.f, 512.f}) {
        CHECK(mesh.area_at(x, 256) == NavGrid::kLand);
    }
    CHECK(mesh.footprint_passable(oe::sim::MoverClass::Car, {0, 256, 150, 60, .4f}));
    CHECK_FALSE(mesh.footprint_passable(oe::sim::MoverClass::Car, {980, 256, 150, 60, .4f}));
    CHECK(mesh.debug_polygons({0, 256, 0}, 512, oe::sim::MoverClass::Car, 1).size() == 1);
    const auto moved = std::move(mesh);
    CHECK(mesh.tile_count() == 0);
    CHECK(mesh.area_at(0, 256) == NavGrid::kOutside);
    CHECK(moved.area_at(0, 256) == NavGrid::kLand);
}

TEST_CASE("nav_mesh road bridges water and steep banks but a waterway stays water") {
    auto map = flat_map();
    for (int row = 0; row < 256; ++row) {
        for (int col = 96; col < 160; ++col) {
            map.cell_grid[row * 256 + col] = 253;
        }
    }
    for (int row = 0; row < 9; ++row) {
        map.terrain.heights[row * 17 + 8] = -320;
    }
    street(map, {-700, 128, 48}, {700, 128, 48});
    street(map, {176, -128, -32}, {176, 640, -32});
    const auto mesh = NavMesh::build(map);
    CHECK(mesh.area_at(176, 512) == NavGrid::kWater);
    CHECK(mesh.area_at(640, 512) == NavGrid::kLand);
    CHECK(mesh.area_at(48, 512) == NavGrid::kOutside);
    CHECK(mesh.area_at(48, 128) == NavGrid::kRoad);
    CHECK(mesh.area_at(0, 128) == NavGrid::kRoad);
    CHECK(mesh.area_at(-192, 128) == NavGrid::kRoad);
}

TEST_CASE("nav_mesh resolves a high terrain index and preserves a concave gate across streets") {
    auto map = flat_map();
    oe::model::TerrainTypes types;
    types.types.resize(81);
    types.types.back().name = "Gate";
    auto& gate = map.entities.emplace_back();
    gate.kind = oe::model::MapEntityKind::VirtualObject;
    gate.reference = "gate";
    gate.area.emplace().points = {{-512, 0, 0}, {512, 0, 0}, {512, 256, 0},
                                  {0, 256, 0}, {0, 512, 0}, {-512, 512, 0}};
    street(map, {-900, 128, 0}, {900, 128, 0});
    const auto mesh = NavMesh::build(map, {&types});
    CHECK(mesh.area_at(256, 128) == 84);
    CHECK(mesh.area_at(-256, 384) == 84);
    CHECK(mesh.area_at(256, 384) == NavGrid::kLand);
    CHECK(mesh.area_at(768, 128) == NavGrid::kRoad);
}

TEST_CASE("nav_mesh excludes unplayable rows and empty tiles") {
    auto map = flat_map();
    std::fill_n(map.cell_grid.begin(), 128 * 256, 255);
    street(map, {-800, 0, 32}, {800, 0, 32});
    const auto mesh = NavMesh::build(map);
    CHECK(mesh.area_at(128, 0) == NavGrid::kOutside);
    CHECK(mesh.area_at(128, 512) == NavGrid::kLand);
    CHECK(mesh.area_at(-1025, 512) == NavGrid::kOutside);
    CHECK(mesh.area_at(128, 769) == NavGrid::kOutside);
    map.cell_grid.assign(256 * 256, 255);
    CHECK(NavMesh::build(map).empty());
    map.terrain.heights.pop_back();
    CHECK(NavMesh::build(map).empty());
}

namespace {
using oe::sim::MoverClass;
using oe::sim::NavMeshScratch;
using oe::Vec3;
constexpr auto squad = MoverClass::Squad;
constexpr Vec3 west{-720, 256, -32}, east{720, 256, -32};
} // namespace

TEST_CASE("nav_mesh funnel stays straight across tiles and turns around a footprint") {
    NavMeshScratch scratch;
    std::vector<Vec3> path;
    auto mesh = NavMesh::build(flat_map(), {.threads = 1});
    CHECK(mesh.line_passable(squad, west, east, scratch));
    REQUIRE(mesh.find_path(squad, west, east, scratch, path));
    REQUIRE(path.size() == 1);
    CHECK(path.back() == east);

    const NavMesh::WalkRect wall[]{{0, 256, 128, 128, 0}};
    mesh = NavMesh::build(flat_map(), {.obstacles = wall, .threads = 2});
    CHECK_FALSE(mesh.line_passable(squad, west, east, scratch));
    REQUIRE(mesh.find_path(squad, west, east, scratch, path));
    REQUIRE(path.size() == 3);
    CHECK(path.back() == east);
    CHECK(std::abs(path.front().y - west.y) >= 128);
    CHECK(mesh.speed(squad, 0, 256, scratch) == 0);
    CHECK(mesh.speed(MoverClass::Car, 0, 256, scratch) == 1);
}

TEST_CASE("nav_mesh filters water, rejects partial paths and snaps within a horizontal radius") {
    auto map = flat_map();
    for (int row = 0; row < 256; ++row) {
        std::fill_n(map.cell_grid.begin() + row * 256 + 96, 64, 253);
    }
    NavMeshScratch scratch;
    std::vector<Vec3> path{east};
    auto mesh = NavMesh::build(map);
    CHECK_FALSE(mesh.find_path(squad, west, east, scratch, path));
    CHECK(path.empty());
    CHECK(mesh.find_path(squad, west, east, scratch, path, /*allow_partial=*/true));
    REQUIRE_FALSE(path.empty());
    CHECK(path.back().x <= 0);
    CHECK_FALSE(mesh.line_passable(squad, west, east, scratch));
    for (auto c : {MoverClass::Diver, MoverClass::Boat}) {
        CHECK(mesh.find_path(c, {80, 0, 0}, {80, 500, 0}, scratch, path));
        CHECK(mesh.line_passable(c, {80, 0, 0}, {80, 500, 0}, scratch));
    }
    CHECK_FALSE(mesh.nearest_passable(squad, {0, 256, 0}, 200, scratch));
    const auto bank = mesh.nearest_passable(squad, {10, 256, 0}, 250, scratch);
    REQUIRE(bank);
    CHECK(bank->x == doctest::Approx(256));
    CHECK(mesh.find_path(squad, *bank, east, scratch, path));
    const auto edge = mesh.nearest_passable(squad, {-1030, 256, 0}, 64, scratch);
    REQUIRE(edge);
    CHECK(edge->x > -1024);

    street(map, {-800, 64, -32}, {800, 64, -32});
    mesh = NavMesh::build(map);
    REQUIRE(mesh.find_path(squad, west, east, scratch, path));
    CHECK(path.size() > 1);
    CHECK(mesh.line_passable(squad, {-700, 64, 0}, {700, 64, 0}, scratch));
}

TEST_CASE("nav_mesh simulation batches walking orders and preserves exact destinations") {
    using namespace oe::sim;
    Simulation sim(flat_map(), SimSetup{});
    for (int i = 0; i < 6; ++i) {
        const float y = static_cast<float>(i) * 100;
        sim.submit(cmd::Spawn{ObjectKind::Person, "", std::to_string(i), {-700, y, -32}, 0, kNoPlayer});
    }
    sim.tick();
    // Reuse the same workers across different batch sizes and inline searches.
    float x = 713;
    for (int count : {6, 1, 2, 5, 1, 6}) {
        for (int i = 0; i < count; ++i) {
            const auto id = sim.world().find_by_name(std::to_string(i));
            sim.submit(cmd::MoveTo{id, {x, static_cast<float>(i) * 100, -32}});
        }
        sim.tick();
        for (int i = 0; i < count; ++i) {
            const auto* mover = sim.world().mover(sim.world().find_by_name(std::to_string(i)));
            REQUIRE(mover);
            REQUIRE(mover->route.size() == 2);
            CHECK(mover->route.back().position.x == x);
        }
        x -= 50;
    }
}

TEST_CASE("nav_mesh simulation respects a water strip missed by coarse cell centres") {
    using namespace oe::sim;
    auto map = flat_map();
    for (int row = 0; row < 256; ++row) {
        std::fill_n(map.cell_grid.begin() + row * 256 + 128, 2, 253);
    }
    Simulation sim(map, SimSetup{});
    REQUIRE(sim.grid().line_passable(squad, west, east));
    sim.submit(cmd::Spawn{ObjectKind::Person, "", "walker", west, 0, kNoPlayer});
    sim.tick();
    const auto id = sim.world().find_by_name("walker");
    sim.submit(cmd::MoveTo{id, east});
    sim.tick();
    REQUIRE(sim.world().mover(id));
    REQUIRE_FALSE(sim.world().mover(id)->route.empty());
    CHECK(sim.world().mover(id)->route.back().position.x <= 0);
}

TEST_CASE("nav_mesh keeps positive terrain speeds distinct per class") {
    oe::model::TerrainTypes types;
    auto& land = types.types.emplace_back();
    land.name = "Land";
    land.speed[static_cast<unsigned>(squad)] = .25f;
    land.speed[static_cast<unsigned>(MoverClass::Animal)] = -1.f;
    const auto mesh = NavMesh::build(flat_map(), {&types});
    NavMeshScratch scratch;
    CHECK(mesh.speed(squad, 128, 256, scratch) == .25f);
    CHECK(mesh.speed(MoverClass::Animal, 128, 256, scratch) == 0);
    CHECK_FALSE(mesh.line_passable(MoverClass::Animal, west, east, scratch));
}

TEST_CASE("nav_mesh a stranded walker rejoins the mesh before continuing") {
    using namespace oe::sim;
    Simulation sim(flat_map(), SimSetup{});
    sim.submit(cmd::Spawn{ObjectKind::Person, "", "stranded", {-1500, 256, -32}, 0, kNoPlayer});
    sim.tick();
    const auto id = sim.world().find_by_name("stranded");
    sim.submit(cmd::MoveTo{id, west});
    sim.tick();
    const auto* mover = sim.world().mover(id);
    REQUIRE(mover);
    REQUIRE(mover->route.size() == 3);
    CHECK(mover->route[1].position.x == -1008); // first walkable edge, one cell inside the map
    CHECK(mover->route.back().position.x == west.x);
    CHECK(sim.world().position(mover->slot).x > -1500);
}

TEST_CASE("nav_mesh a stranded walker cannot cross a disconnected wall") {
    using namespace oe::sim;
    auto map = flat_map();
    auto& house = map.objects.emplace_back();
    house.kind = oe::model::MapObjectKind::House;
    house.position = {0, 256, -32};
    house.bounds = {{-120, -500, -32}, {120, 1000, 200}};
    Simulation sim(map, {});
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "walker", {-1500, 256, -32}, 0, kNoPlayer});
    const auto id = sim.world().find_by_name("walker");
    sim.submit(cmd::MoveTo{id, east});
    sim.tick();
    REQUIRE_FALSE(sim.world().mover(id)->route.empty());
    CHECK(sim.world().mover(id)->route.back().position.x < 0);
}

TEST_CASE("nav_mesh walkers detour around narrow buildings and explicit prop shapes") {
    using namespace oe::sim;
    auto map = flat_map();
    auto& barrier = map.objects.emplace_back();
    barrier.position = {0, 256, -32};
    SimSetup setup;
    SUBCASE("a narrow building on an authored path") {
        barrier.kind = oe::model::MapObjectKind::House;
        barrier.bounds = {{-24, 96, -32}, {24, 416, 200}};
        auto& path = map.entities.emplace_back();
        path.kind = oe::model::MapEntityKind::Path;
        path.name = "cross";
        path.points = {west, east};
    }
    SUBCASE("a patrol rejoins beyond an inaccessible courtyard") {
        barrier.kind = oe::model::MapObjectKind::House;
        barrier.prototype = "courtyard";
        auto& walls = setup.collision[barrier.prototype];
        for (float side : {-128.f, 128.f}) {
            walls.push_back({oe::model::CollisionShape::Type::Box, {side, 0, 80}, {4, 132, 80}, {}});
            walls.push_back({oe::model::CollisionShape::Type::Box, {0, side, 80}, {132, 4, 80}, {}});
        }
        auto& path = map.entities.emplace_back();
        path.kind = oe::model::MapEntityKind::Path;
        path.name = "cross";
        path.points = {west, barrier.position, east};
    }
    SUBCASE("a prop with no bounds") {
        barrier.kind = oe::model::MapObjectKind::Object;
        barrier.prototype = "street/fence";
        setup.collision[barrier.prototype].push_back(
            {oe::model::CollisionShape::Type::Box, {0, 0, 80}, {4, 128, 80}, {}});
    }
    Simulation sim(map, setup);
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "walker", west, 0, kNoPlayer});
    const auto id = sim.world().find_by_name("walker");
    if (map.entities.empty()) {
        sim.submit(cmd::MoveTo{id, east});
    } else {
        sim.submit(cmd::FollowPath{id, "cross"});
    }
    sim.tick();
    const auto* walker = sim.world().mover(id);
    REQUIRE(walker->route.size() > 2);
    for (int i = 0; i < 600 && !walker->actions.empty(); ++i) {
        sim.tick();
        const auto p = sim.world().position(walker->slot);
        REQUIRE((std::abs(p.x) >= 4 || std::abs(p.y - 256) >= 120));
    }
    CHECK(sim.world().position(walker->slot).x == east.x);
}

TEST_CASE("nav_mesh only fixed ground-level street panels block walkers by bounds") {
    using namespace oe::sim;
    auto map = flat_map();
    auto& panel = map.objects.emplace_back();
    panel.kind = oe::model::MapObjectKind::Object;
    panel.prototype = "Street/Panel";
    panel.position = {0, 256, -32};
    panel.bounds = {{-4, 176, -32}, {4, 336, 96}};
    oe::model::TerrainTypes types;
    types.types.emplace_back().name = "Passable";
    types.types.back().speed.fill(1);
    SimSetup setup;
    setup.terrain_types = &types;
    setup.collision.try_emplace("street/panel"); // imported without shapes
    setup.units["street/panel"].surface_terrain = "Barricade";
    bool blocks = false;
    SUBCASE("a solid fence between grid centres") {
        blocks = true;
    }
    SUBCASE("collision is explicitly disabled") {
        setup.units["street/panel"].collision = false;
    }
    SUBCASE("the importer did not retain the collision flag") {
        setup.units.clear();
    }
    SUBCASE("an animated gate") {
        setup.units["street/panel"].animations = {"open", "close"};
    }
    SUBCASE("the surface allows walking") {
        setup.units["street/panel"].surface_terrain = "Passable";
    }
    SUBCASE("a wide street piece") {
        panel.bounds.min.x = -72;
        panel.bounds.max.x = 72;
    }
    SUBCASE("a raised sign") {
        panel.bounds.min.z += 64;
        panel.bounds.max.z += 64;
    }
    SUBCASE("the panel crosses a road between grid centres") {
        street(map, west, east);
    }
    Simulation sim(map, setup);
    CHECK(sim.grid().line_passable(squad, west, east) == !blocks);
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "walker", west, 0, kNoPlayer});
    const auto id = sim.world().find_by_name("walker");
    sim.submit(cmd::MoveTo{id, east});
    sim.tick();
    const auto* walker = sim.world().mover(id);
    REQUIRE(walker);
    REQUIRE_FALSE(walker->route.empty());
    CHECK(walker->route.back().position.x == east.x);
    const bool detour = std::ranges::any_of(walker->route, [](const auto& point) {
        return std::abs(point.position.y - west.y) >= 80;
    });
    CHECK(detour == blocks);
}

TEST_CASE("nav_mesh rebuilds only the obstructed corridor tile and counts overlapping buildings") {
    auto map = flat_map();
    for (int row = 0; row < 256; ++row) {
        if (row < 112 || row >= 144) {
            std::fill_n(map.cell_grid.begin() + row * 256, 256, 255);
        }
    }
    auto mesh = NavMesh::build(map);
    NavMeshScratch scratch;
    std::vector<Vec3> path;
    REQUIRE(mesh.find_path(squad, west, east, scratch, path));
    const NavMesh::WalkRect building{-384, 256, 32, 128, .3f};
    mesh.add_obstacle(building);
    mesh.add_obstacle(building);
    CHECK(mesh.find_path(squad, west, east, scratch, path));
    const auto rebuilt_tile_count = mesh.rebuild_dirty_tiles();
    CHECK(rebuilt_tile_count == 1);
    CHECK(rebuilt_tile_count < mesh.tile_count());
    // Only routes through the rebuilt tile need another look.
    CHECK(mesh.rebuilt_touches(west, east));
    CHECK_FALSE(mesh.rebuilt_touches(east, {800, 256, -32}));
    CHECK_FALSE(mesh.find_path(squad, west, east, scratch, path));
    CHECK(mesh.find_path(MoverClass::Car, west, east, scratch, path));
    mesh.remove_obstacle(building);
    CHECK(mesh.rebuild_dirty_tiles() == 0);
    CHECK_FALSE(mesh.find_path(squad, west, east, scratch, path));
    mesh.remove_obstacle(building);
    CHECK(mesh.rebuild_dirty_tiles() == 1);
    CHECK(mesh.find_path(squad, west, east, scratch, path));
    CHECK(mesh.line_passable(squad, west, east, scratch));
}

TEST_CASE("nav_mesh a runtime gate closes and restores a street across a tile seam") {
    oe::model::TerrainTypes types;
    types.types.emplace_back().name = "Closed";
    auto& open = types.types.emplace_back();
    open.name = "Open";
    open.speed.fill(1);
    auto map = flat_map();
    street(map, west, east);
    auto mesh = NavMesh::build(map, {&types});
    NavMeshScratch scratch;
    std::vector<Vec3> path;
    const Vec3 gate[]{{-16, -256, 0}, {16, -256, 0}, {16, 768, 0}, {-16, 768, 0}};
    REQUIRE(mesh.find_path(squad, west, east, scratch, path));
    const NavMesh::WalkRect car{0, 256, 100, 40, .1f};
    CHECK(mesh.footprint_passable(MoverClass::Car, car));
    CHECK_FALSE(mesh.set_area_terrain(gate, "missing"));
    CHECK(mesh.rebuild_dirty_tiles() == 0);
    REQUIRE(mesh.set_area_terrain(gate, "closed"));
    CHECK(mesh.rebuild_dirty_tiles() == 2);
    CHECK_FALSE(mesh.find_path(squad, west, east, scratch, path));
    CHECK(mesh.area_at(8, 256) == 4);
    CHECK_FALSE(mesh.footprint_passable(MoverClass::Car, car));
    REQUIRE(mesh.set_area_terrain(gate, "Open"));
    CHECK(mesh.rebuild_dirty_tiles() == 2);
    CHECK(mesh.area_at(8, 256) == NavGrid::kRoad);
    CHECK(mesh.footprint_passable(MoverClass::Car, car));
    CHECK(mesh.find_path(squad, west, east, scratch, path));
}

TEST_CASE("nav_mesh simulation updates an active walk when a narrow gate closes") {
    using namespace oe::sim;
    auto map = flat_map();
    auto& gate = map.entities.emplace_back();
    gate.kind = oe::model::MapEntityKind::VirtualObject;
    gate.name = "gate";
    gate.area.emplace().points = {{-16, -256, 0}, {16, -256, 0}, {16, 768, 0}, {-16, 768, 0}};
    oe::model::TerrainTypes types;
    types.types.emplace_back().name = "Closed";
    types.types.emplace_back().name = "Open";
    types.types.back().speed.fill(1);
    SimSetup setup;
    setup.terrain_types = &types;
    Simulation sim(map, setup);
    sim.submit(cmd::Spawn{ObjectKind::Person, "", "walker", west, 0, kNoPlayer});
    sim.tick();
    const auto id = sim.world().find_by_name("walker");
    sim.submit(cmd::MoveTo{id, east});
    sim.tick();
    REQUIRE_FALSE(sim.world().mover(id)->route.empty());
    sim.submit(cmd::SetAreaTerrain{0, "Closed"});
    sim.tick();
    CHECK(sim.grid().line_passable(squad, west, east));
    REQUIRE_FALSE(sim.world().mover(id)->route.empty());
    CHECK(sim.world().mover(id)->route.back().position.x <= -16);
    sim.submit(cmd::SetAreaTerrain{0, "Open"});
    sim.submit(cmd::MoveTo{id, east});
    sim.tick();
    REQUIRE_FALSE(sim.world().mover(id)->route.empty());
    CHECK(sim.world().mover(id)->route.back().position.x == doctest::Approx(east.x));
}

TEST_CASE("nav_mesh simulation hides shows and removes a placed wall") {
    using namespace oe::sim;
    auto map = flat_map();
    auto& wall = map.objects.emplace_back();
    wall.kind = oe::model::MapObjectKind::House;
    wall.name = "wall";
    wall.prototype = "wall";
    wall.position = {0, 256, -32};
    SimSetup setup;
    setup.fire.prototypes["wall"].material = "wood";
    setup.collision["wall"].push_back({oe::model::CollisionShape::Type::Box, {0, 0, 80}, {2, 600, 80}, {}});
    Simulation sim(map, setup);
    sim.submit(cmd::Spawn{ObjectKind::Person, "", "walker", west, 0, kNoPlayer});
    sim.tick();
    const auto id = sim.world().find_by_name("walker");
    const auto house = sim.world().find_by_name("wall");
    auto crosses = [&] {
        sim.submit(cmd::MoveTo{id, east});
        sim.tick();
        const auto* m = sim.world().mover(id);
        return m && !m->route.empty() && m->route.back().position.x > 0;
    };
    CHECK_FALSE(crosses());
    sim.submit(cmd::SetHidden{house, true});
    CHECK(crosses());
    sim.submit(cmd::SetHidden{house, false});
    CHECK_FALSE(crosses());
    SUBCASE("collapse removes standing walls") {
        sim.submit(cmd::SetFireValue{house, {}, FireValue::BurnStatus, static_cast<float>(BurnStatus::FullBurned)});
        CHECK(crosses());
    }
    SUBCASE("deletion removes standing walls") {
        sim.submit(cmd::Remove{house});
        CHECK(crosses());
    }
    sim.submit(cmd::Spawn{ObjectKind::Object, "wall", "rubble", {0, 256, -32}, 0, kNoPlayer});
    CHECK_FALSE(crosses());
    sim.submit(cmd::SetPosition{sim.world().find_by_name("rubble"), {0, 1200, -32}});
    CHECK(crosses());
}

TEST_CASE("nav_mesh car placement and detours see a strip between coarse cell centres") {
    using namespace oe::sim;
    auto map = flat_map();
    for (int row = 96; row < 160; ++row) {
        std::fill_n(map.cell_grid.begin() + row * 256 + 128, 2, 253);
    }
    SimSetup setup;
    setup.units["car"].mover_class = MoverClass::Car;
    setup.vehicle_sizes["car"] = {200, 80};
    Simulation sim(map, setup);
    constexpr Vec3 start{-480, 256, -32}; // The water is within the watched unit's debug square.
    REQUIRE(sim.grid().line_passable(MoverClass::Car, start, east));
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "driver", start, 0, kNoPlayer});
    const auto id = sim.world().find_by_name("driver");
    REQUIRE(sim.world().mover(id));
    const Vec3 at{-65, 256, -32};
    CHECK_FALSE(sim.place_free(id, at, 0));
    CHECK(sim.place_free(id, at, 1.5707963f));
    const auto nearby = sim.nearest_free_place(id, at, 0, 100);
    REQUIRE(nearby);
    CHECK(sim.place_free(id, *nearby, 0));
    sim.trace_path(id);
    CHECK(sim.path_live().polygons.empty());
    const auto triangles = sim.path_live(true).polygons;
    CHECK(std::ranges::any_of(triangles, [](const auto& t) {
        return t.area == NavGrid::kWater && !t.passable && t.a.z < 0;
    }));
    sim.submit(cmd::MoveTo{id, east});
    sim.tick();
    const auto& route = sim.world().mover(id)->route;
    REQUIRE(route.size() > 2);
    CHECK(route.back().position.x > 500);
    CHECK(std::ranges::any_of(route, [](const auto& w) { return std::abs(w.position.y - west.y) > 128; }));
}

TEST_CASE("nav_mesh parking uses the walls of a garage and respects hiding") {
    using namespace oe::sim;
    auto map = flat_map();
    auto& garage = map.objects.emplace_back();
    garage.kind = oe::model::MapObjectKind::House;
    garage.prototype = garage.name = "garage";
    garage.position = {0, 256, -32};
    garage.bounds = {{-400, 0, -32}, {400, 512, 200}};
    SimSetup setup;
    setup.collision["garage"].push_back({oe::model::CollisionShape::Type::Box, {250, 0, 80}, {5, 200, 80}, {}});
    setup.vehicle_sizes["car"] = {200, 80};
    setup.units["car"].mover_class = MoverClass::Car;
    Simulation sim(map, setup);
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "driver", west, 0, kNoPlayer});
    const auto id = sim.world().find_by_name("driver");
    CHECK(sim.place_free(id, {0, 256, -32}, 0.4f));
    CHECK_FALSE(sim.place_free(id, {200, 256, -32}, 0));
    sim.submit(cmd::SetHidden{sim.world().find_by_name("garage"), true});
    sim.tick();
    CHECK(sim.place_free(id, {200, 256, -32}, 0));
}

TEST_CASE("nav_mesh a gate with a passable surface leaves blocking to its script area") {
    using namespace oe::sim;
    auto map = flat_map();
    auto place = [&](const char* name, float x) {
        auto& o = map.objects.emplace_back();
        o.kind = oe::model::MapObjectKind::Object;
        o.prototype = o.name = name;
        o.position = {x, 256, -32};
        o.bounds = {{x - 10, 56, -32}, {x + 10, 456, 200}};
    };
    place("gate", 0);
    place("wall", 512);
    auto& area = map.entities.emplace_back();
    area.kind = oe::model::MapEntityKind::VirtualObject;
    area.name = "vogate";
    area.reference = "Freely accessible";
    area.area.emplace().points = {{-64, 56, 0}, {64, 56, 0}, {64, 456, 0}, {-64, 456, 0}};
    oe::model::TerrainTypes types;
    types.types.emplace_back().name = "Barricade";
    for (const char* name : {"Road", "Freely accessible"}) {
        types.types.emplace_back().name = name;
        types.types.back().speed.fill(1);
    }
    SimSetup setup;
    setup.terrain_types = &types;
    for (const char* name : {"gate", "wall"}) {
        setup.collision[name].push_back({oe::model::CollisionShape::Type::Box, {0, 0, 80}, {5, 200, 80}, {}});
    }
    setup.units["gate"].surface_terrain = "Road";
    setup.units["wall"].surface_terrain = "Barricade";
    setup.vehicle_sizes["car"] = {200, 80};
    setup.units["car"].mover_class = MoverClass::Car;
    Simulation sim(map, setup);
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "driver", {-512, 256, -32}, 0, kNoPlayer});
    const auto id = sim.world().find_by_name("driver");
    CHECK(sim.place_free(id, {0, 256, -32}, 0));
    CHECK(sim.grid().passable(MoverClass::Squad, 0, 256));
    CHECK_FALSE(sim.place_free(id, {512, 256, -32}, 0));
    CHECK_FALSE(sim.grid().passable(MoverClass::Squad, 512, 256));
    sim.submit(cmd::SetAreaTerrain{0, "Barricade"}); // the script closes the gate
    sim.tick();
    CHECK_FALSE(sim.grid().passable(MoverClass::Car, 0, 256));
    CHECK_FALSE(sim.grid().passable(MoverClass::Squad, 0, 256));
    sim.submit(cmd::SetAreaTerrain{0, "Freely accessible"});
    sim.tick();
    CHECK(sim.grid().passable(MoverClass::Car, 0, 256));
    CHECK(sim.grid().passable(MoverClass::Squad, 0, 256));
}

TEST_CASE("nav_mesh synthetic tile build and car path timings") {
    using Clock = std::chrono::steady_clock;
    auto map = flat_map();
    for (int row = 80; row < 176; ++row) {
        std::fill_n(map.cell_grid.begin() + row * 256 + 112, 32, 253);
    }
    const auto start = Clock::now();
    auto mesh = NavMesh::build(map, {.threads = 1});
    const auto built = Clock::now();
    REQUIRE(mesh.tile_count() == 2);
    NavMeshScratch scratch;
    std::vector<Vec3> path;
    REQUIRE(mesh.find_path(MoverClass::Car, west, east, scratch, path));
    REQUIRE(path.size() > 1);
    constexpr int queries = 1000;
    const auto begin = Clock::now();
    int found = 0;
    for (int i = 0; i < queries; ++i) {
        found += mesh.find_path(MoverClass::Car, west, east, scratch, path);
    }
    const auto end = Clock::now();
    CHECK(found == queries);
    std::printf("nav_mesh single worker, two tiles: %.3f ms/tile including setup, %.3f us/car path\n",
                std::chrono::duration<double, std::milli>(built - start).count() / 2,
                std::chrono::duration<double, std::micro>(end - begin).count() / queries);
}

TEST_CASE("nav_mesh dense tile car footprint timing") {
    std::vector<NavMesh::WalkRect> boxes;
    for (int y = -160; y < 700; y += 96) {
        for (int x = -920; x < -50; x += 96) {
            boxes.push_back({float(x), float(y), 16, 16, 0});
        }
    }
    const auto mesh = NavMesh::build(flat_map(), {.obstacles = boxes, .threads = 1});
    REQUIRE_FALSE(mesh.empty());
    // Walk-only obstacles split the terrain into many polygons with car access.
    constexpr int queries = 1000;
    int clear = 0;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < queries; ++i) {
        clear += mesh.footprint_passable(MoverClass::Car, {-512, 256, 100, 40, float(i) * .01f});
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    CHECK(clear == queries);
    std::printf("nav_mesh dense tile: %.3f us/car footprint\n",
                std::chrono::duration<double, std::micro>(elapsed).count() / queries);
}

TEST_CASE("nav_mesh a dragged object's footprint catches up where it comes to rest") {
    using namespace oe::sim;
    SimSetup setup;
    setup.collision["plank"].push_back({oe::model::CollisionShape::Type::Box, {0, 0, 80}, {60, 60, 80}, {}});
    Simulation sim(flat_map(), setup);
    const auto person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "puller", {-600, 256, -32}, 0, kNoPlayer});
    const auto plank = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "plank", "plank", {-450, 256, -32}, 0, kNoPlayer});
    cmd::PushOrder pull;
    pull.object = person;
    pull.kind = OrderKind::Pull;
    pull.target = plank;
    pull.insert = ActionInsert::NewList;
    sim.execute(pull);
    sim.tick();
    REQUIRE(sim.world().mover(person)->pulling == plank);
    sim.execute(cmd::MoveTo{person, {600, 256, -32}});
    for (int i = 0; i < 600 && (i < 2 || !sim.world().mover(person)->actions.empty()); ++i) {
        sim.tick();
    }
    sim.tick();
    const Vec3 rest = sim.world().position(sim.world().slot(plank));
    CHECK(rest.x > 300);
    CHECK_FALSE(sim.grid().passable(squad, rest.x, rest.y));
    CHECK(sim.grid().passable(squad, -450, 256));
}

TEST_CASE("nav_mesh a traffic pedestrian recruited into the squad can idle and frees its spawn slot") {
    using namespace oe::sim;
    auto map = flat_map();
    auto& path = map.entities.emplace_back();
    path.kind = oe::model::MapEntityKind::Path;
    path.name = "across";
    path.points = {west, east};
    auto& spawn = map.entities.emplace_back();
    spawn.kind = oe::model::MapEntityKind::SpawnPoint;
    spawn.reference = "across";
    spawn.spawn.interval = 1;
    spawn.spawn.limit = 1;
    spawn.spawns = {{"walker", 1}};
    SimSetup setup;
    setup.traffic = true;
    Simulation sim(map, setup);
    for (int i = 0; i < 40 && !sim.traffic_alive(); ++i) sim.tick();
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    REQUIRE(snapshot.spawned.size() == 1);
    const auto id = snapshot.spawned.front().id;
    sim.execute(cmd::SetPersonValue{id, PersonValue::Role, static_cast<float>(PersonRole::Squad)});
    sim.execute(cmd::ClearActions{id});
    sim.tick();
    REQUIRE(sim.world().exists(id));
    CHECK_FALSE(sim.world().mover(id)->traffic);
    CHECK((sim.world().flags(sim.world().slot(id)) & kTraffic) == 0);
    CHECK(sim.traffic_alive() == 0);
    CHECK(sim.stats().traffic_arrived == 0);
    for (int i = 0; i < 40 && !sim.traffic_alive(); ++i) sim.tick();
    CHECK(sim.traffic_alive() == 1);
    CHECK(sim.world().exists(id));
}

TEST_CASE("nav_mesh a traffic pedestrian turned suspect cannot escape through a sealed building") {
    using namespace oe::sim;
    auto map = flat_map();
    auto& house = map.objects.emplace_back();
    house.kind = oe::model::MapObjectKind::House;
    house.position = {0, 256, -32};
    house.bounds = {{-120, -500, -32}, {120, 1000, 200}};
    auto& path = map.entities.emplace_back();
    path.kind = oe::model::MapEntityKind::Path;
    path.name = "across";
    path.points = {west, east};
    auto& spawn = map.entities.emplace_back();
    spawn.kind = oe::model::MapEntityKind::SpawnPoint;
    spawn.name = "pedestrians";
    spawn.reference = "across";
    spawn.spawn.interval = 1;
    spawn.spawn.limit = 1;
    spawn.spawns = {{"walker", 1}};
    SimSetup setup;
    setup.traffic = true;
    Simulation sim(map, setup);
    for (int i = 0; i < 40 && !sim.traffic_alive(); ++i) sim.tick();
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    REQUIRE(snapshot.spawned.size() == 1);
    const auto id = snapshot.spawned.front().id;
    sim.execute(cmd::SetPersonValue{id, PersonValue::Role, static_cast<float>(PersonRole::Gangster)});
    sim.execute(cmd::SetObjectPath{id, "across"});
    sim.execute(cmd::FollowPath{id, "across"});
    for (int i = 0; i < 200; ++i) {
        sim.tick();
        REQUIRE(sim.world().exists(id));
        CHECK(sim.world().position(sim.world().slot(id)).x < -120);
    }
    CHECK(sim.world().mover(id)->actions.empty());
}

TEST_CASE("nav_mesh open house patrols use the doorway or stop at a sealed partition") {
    using namespace oe::sim;
    auto map = flat_map();
    auto& house = map.objects.emplace_back();
    house.kind = oe::model::MapObjectKind::OpenHouse;
    house.prototype = "hall";
    house.name = "hall";
    house.position = {8, 256, -32};
    house.bounds = {{-376, -256, -32}, {392, 768, 180}};
    constexpr Vec3 start{-200, 256, -32}, goal{200, 256, -32};
    auto& path = map.entities.emplace_back();
    path.kind = oe::model::MapEntityKind::Path;
    path.name = "patrol";
    path.points = {start, goal};

    SimSetup setup;
    auto& parts = setup.interior_meshes[house.prototype];
    parts.push_back({{{-384, -512, 0}, {384, -512, 0}, {384, 512, 0}, {-384, 512, 0}},
                     {0, 1, 2, 0, 2, 3}, true});
    // Thin panels reach both map edges. The lintel leaves a door at world y = 384..512.
    const auto panel = [&](float y0, float y1, float bottom) {
        parts.push_back({{{0, y0, bottom}, {0, y1, bottom}, {0, y1, 200}, {0, y0, 200}},
                         {0, 1, 2, 0, 2, 3}, false});
    };
    panel(-512, 128, 0);
    panel(256, 512, 0);
    bool sealed = false;
    SUBCASE("with a door") { panel(128, 256, 160); }
    SUBCASE("without a door") {
        panel(128, 256, 0);
        sealed = true;
    }

    Simulation sim(map, setup);
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "walker", start, 0, kNoPlayer});
    const auto id = sim.world().find_by_name("walker");
    const auto hall = sim.world().find_by_name("hall");
    REQUIRE(hall);
    sim.execute(cmd::SetPersonBehaviour{id, cmd::BehaviourSetting::EnteredHouse, 0, false, {}, hall});
    const auto* walker = sim.world().mover(id);
    REQUIRE(walker);
    REQUIRE(walker->house == hall);
    sim.submit(cmd::FollowPath{id, "patrol"});
    Vec3 previous = start;
    for (int i = 0; i < 600; ++i) {
        sim.tick();
        const auto pos = sim.world().position(walker->slot);
        if (previous.x < house.position.x && pos.x >= house.position.x) {
            REQUIRE_FALSE(sealed);
            const float t = (house.position.x - previous.x) / (pos.x - previous.x);
            const float y = previous.y + t * (pos.y - previous.y);
            CHECK(y >= 384);
            CHECK(y <= 512);
        }
        previous = pos;
        if (walker->actions.empty()) break;
    }
    CHECK(walker->actions.empty());
    if (sealed) CHECK(previous.x < house.position.x);
    else CHECK(distance_xy(previous, goal) < 1);
}

TEST_CASE("nav_mesh scripted flight stays marked and takes a walkable route to the map edge") {
    using namespace oe::sim;
    auto map = flat_map();
    auto& house = map.objects.emplace_back();
    house.kind = oe::model::MapObjectKind::House;
    house.position = {0, 256, -32};
    // Give the building a solid wall all the way to its bounds. Bounds alone
    // reserve a strip for door approaches and do not describe the wall.
    house.bounds = {{-90, 96, -32}, {90, 416, 200}};
    house.prototype = "solid";
    SimSetup setup;
    setup.collision[house.prototype].push_back(
        {oe::model::CollisionShape::Type::Box, {0, 0, 80}, {90, 160, 80}, {}});
    auto& path = map.entities.emplace_back();
    path.kind = oe::model::MapEntityKind::Path;
    path.name = "exit";
    path.points = {west, {3000, 256, -32}};
    Simulation sim(map, setup);
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "runner", west, 0, kNoPlayer});
    const auto id = sim.world().find_by_name("runner");
    sim.execute(cmd::SetPersonValue{id, PersonValue::Role, static_cast<float>(PersonRole::Gangster)});
    sim.execute(cmd::SetPersonBehaviour{id, cmd::BehaviourSetting::Fleeing, 0, true, {}});
    sim.execute(cmd::SetObjectPath{id, "exit"});
    sim.execute(cmd::MoveTo{id, west});
    sim.execute(cmd::FollowPath{id, "exit", ActionInsert::Append});
    Snapshot snapshot;
    for (int i = 0; i < 600; ++i) {
        sim.tick();
        const auto* mover = sim.world().mover(id);
        REQUIRE(mover);
        const Vec3 at = sim.world().position(mover->slot);
        CHECK_FALSE((std::abs(at.x) < 80 && std::abs(at.y - 256) < 150));
        if (mover->actions.empty()) break;
        CHECK(mover->actions.front().type != Action::Type::Flee);
        sim.write_snapshot(snapshot);
        CHECK((snapshot.find(id)->flags & kFleeingSuspect) != 0);
    }
    const auto end = sim.world().position(sim.world().slot(id));
    CHECK(end.x > 950);
    CHECK(end.x <= 1024);
}

TEST_CASE("nav_mesh validates triangle lists before applying their height bounds") {
    oe::sim::NavMesh::WalkMesh mesh;
    mesh.vertices = {{0, 0, 0}, {0, 1, 0}, {1, 1, 0}};
    mesh.indices = {0, 1, 2};
    CHECK(mesh.valid());
    mesh.indices[2] = 3;
    CHECK_FALSE(mesh.valid());
    mesh.indices.pop_back();
    CHECK_FALSE(mesh.valid());
    mesh.indices.push_back(2);
    mesh.vertices[0].z = 1e9f;
    CHECK_FALSE(mesh.valid());
}

TEST_CASE("nav_mesh batched crowd orders resolve distinct standing spots before routing") {
    using namespace oe::sim;
    Simulation sim(flat_map(), SimSetup{});
    std::vector<ObjectId> ids;
    for (int i = 0; i < 4; ++i) {
        const std::string name = "crowd_" + std::to_string(i);
        sim.submit(cmd::Spawn{ObjectKind::Person, "", name, {west.x, west.y + static_cast<float>(i) * 60, -32}, 0,
                              kNoPlayer});
    }
    sim.tick();
    for (int i = 0; i < 4; ++i) {
        const ObjectId id = sim.world().find_by_name("crowd_" + std::to_string(i));
        REQUIRE(id);
        ids.push_back(id);
        sim.submit(cmd::MoveTo{id, east});
    }
    sim.tick();
    std::vector<Vec3> ends;
    for (const ObjectId id : ids) {
        const auto* mover = sim.world().mover(id);
        REQUIRE(mover);
        REQUIRE_FALSE(mover->route.empty());
        ends.push_back(mover->route.back().position);
    }
    for (std::size_t i = 0; i < ends.size(); ++i) {
        for (std::size_t j = i + 1; j < ends.size(); ++j) {
            CHECK(distance_xy(ends[i], ends[j]) >= 44.0f);
        }
    }
}

TEST_CASE("nav_mesh open house interior meshes route around partitions at interior floor height") {
    using namespace oe::sim;
    auto map = flat_map();
    oe::model::MapObject house;
    house.kind = oe::model::MapObjectKind::OpenHouse;
    house.id = 10;
    house.name = "house";
    house.prototype = "open_house.e4p";
    house.position = {0, 0, 0};
    house.rotation = rotation_z(0);
    house.bounds = {{-500, -500, 0}, {500, 500, 350}};
    map.objects.push_back(house);

    // Raised interior floor at z = 200 (above terrain at -32) and an interior wall at x = 0
    // blocking y = [-450, 150], leaving a doorway at y = [150, 450].
    NavMesh::WalkMesh floor;
    floor.vertices = {{-450, -450, 200}, {450, -450, 200}, {450, 450, 200}, {-450, 450, 200}};
    floor.indices = {0, 1, 2, 0, 2, 3};
    floor.walkable = true;

    NavMesh::WalkMesh wall;
    wall.vertices = {{-16, -450, 200}, {16, -450, 200}, {16, 150, 200}, {-16, 150, 200},
                     {-16, -450, 350}, {16, -450, 350}, {16, 150, 350}, {-16, 150, 350}};
    wall.indices = {
        0, 1, 5, 0, 5, 4, 1, 2, 6, 1, 6, 5,
        2, 3, 7, 2, 7, 6, 3, 0, 4, 3, 4, 7,
        4, 5, 6, 4, 6, 7,
    };
    wall.walkable = false;

    SimSetup setup;
    setup.interior_meshes["open_house.e4p"] = {floor, wall};
    bool garage = false;
    float car_z = 200;
    SUBCASE("partition and doorway") {}
    SUBCASE("garage floor") {
        garage = true;
        setup.interior_meshes["open_house.e4p"] = {floor};
        SUBCASE("parked on this floor") {}
        SUBCASE("parked below") { car_z = 0; }
    }
    Simulation sim(map, setup);

    if (garage) sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "car", {0, -100, car_z}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "walker", {-300, -100, 200}, 0, kNoPlayer});
    const ObjectId person = sim.world().find_by_name("walker");
    REQUIRE(person);
    sim.execute(cmd::SetPersonBehaviour{person, cmd::BehaviourSetting::EnteredHouse, 0, false, {}, ObjectId{10}});
    sim.submit(cmd::MoveTo{person, {300, -100, 0}});

    bool routed_through_doorway = false;
    bool hit_wall = false;
    bool crossed_car = false;
    float min_z = 1e9f;
    for (int i = 0; i < 600; ++i) {
        sim.tick();
        const auto* mover = sim.world().mover(person);
        REQUIRE(mover);
        const Vec3 p = sim.world().position(mover->slot);
        min_z = std::min(min_z, p.z);
        if (std::abs(p.x) < 16 && p.y < 140) hit_wall = true;
        if (std::abs(p.x) < 120 && std::abs(p.y + 100) < 55) crossed_car = true;
        if (p.y > 150) routed_through_doorway = true;
        if (mover->actions.empty()) break;
    }
    const Vec3 end = sim.world().position(sim.world().slot(person));
    if (garage) {
        CHECK(crossed_car == (car_z == 0));
    } else {
        CHECK_FALSE(hit_wall);
        CHECK(routed_through_doorway);
    }
    CHECK(min_z > 180.0f);
    CHECK(distance_xy(end, {300, -100, 200}) < 40.0f);
}

TEST_CASE("nav_mesh pedestrians steer around vehicles, stop outside targets inside them, and step out") {
    using namespace oe::sim;
    auto map = flat_map();
    Simulation sim(map, SimSetup{});

    // Spawn a parked vehicle at (0, 0) (default size 240 x 110).
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "truck", {0, 0, 0}, 0, kHostPlayer});
    const ObjectId truck = sim.world().find_by_name("truck");
    REQUIRE(truck);

    // 1. Walking past the vehicle must stay outside its footprint.
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "ff1", {-300, 0, 0}, 0, kHostPlayer});
    const ObjectId ff1 = sim.world().find_by_name("ff1");
    REQUIRE(ff1);
    sim.submit(cmd::MoveTo{ff1, {300, 0, 0}});
    for (int i = 0; i < 600; ++i) {
        sim.tick();
        const Vec3 p = sim.world().position(sim.world().slot(ff1));
        const bool inside = std::abs(p.x) < 120.0f && std::abs(p.y) < 55.0f;
        CHECK_FALSE(inside);
        if (sim.world().mover(ff1)->actions.empty()) break;
    }
    CHECK(sim.world().position(sim.world().slot(ff1)).x > 250.0f);

    // 2. Ordering a MoveTo directly inside the vehicle stops cleanly outside it.
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "ff2", {-250, 10, 0}, 0, kHostPlayer});
    const ObjectId ff2 = sim.world().find_by_name("ff2");
    REQUIRE(ff2);
    sim.submit(cmd::MoveTo{ff2, {0, 0, 0}});
    for (int i = 0; i < 300; ++i) {
        sim.tick();
        if (sim.world().mover(ff2)->actions.empty()) break;
    }
    const Vec3 end2 = sim.world().position(sim.world().slot(ff2));
    CHECK(std::abs(end2.x) >= 120.0f);

    // 3. A person already inside a vehicle (e.g. driven over) steps back out when walking.
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "ff3", {0, 10, 0}, 0, kHostPlayer});
    const ObjectId ff3 = sim.world().find_by_name("ff3");
    REQUIRE(ff3);
    sim.submit(cmd::MoveTo{ff3, {0, 200, 0}});
    for (int i = 0; i < 120; ++i) {
        sim.tick();
        if (sim.world().mover(ff3)->actions.empty()) break;
    }
    CHECK(sim.world().position(sim.world().slot(ff3)).y >= 55.0f);
}

TEST_CASE("nav_mesh U-shaped elevator (Aufzug) remains enterable from the front") {
    using namespace oe::sim;
    auto map = flat_map();
    oe::model::MapObject elev;
    elev.kind = oe::model::MapObjectKind::Object;
    elev.id = 20;
    elev.name = "Aufzug";
    elev.prototype = "aufzug.e4p";
    elev.position = {0, 0, 0};
    elev.rotation = rotation_z(0.64f);
    elev.bounds = {{-80, -80, 0}, {80, 80, 150}};
    map.objects.push_back(elev);

    SimSetup setup;
    // Exact Geom dimensions from FUBMP's Aufzug.e4p.
    setup.collision["aufzug.e4p"] = {
        {oe::model::CollisionShape::Type::Box, {-0.85f, -55.69f, 75.0f}, {125.57f * 0.5f, 21.79f * 0.5f, 75.38f}, rotation_z(0)},
        {oe::model::CollisionShape::Type::Box, {-0.80f, 54.10f, 75.0f}, {125.57f * 0.5f, 21.79f * 0.5f, 75.38f}, rotation_z(0)},
        {oe::model::CollisionShape::Type::Box, {-57.15f, -2.81f, 75.0f}, {8.28f * 0.5f, 110.15f * 0.5f, 75.38f}, rotation_z(0)},
    };
    Simulation sim(map, setup);

    const float c = std::cos(0.64f), s = std::sin(0.64f);
    const Vec3 front{103.0f * c, 103.0f * s, 0};
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "ff", front, 0, kHostPlayer});
    const ObjectId ff = sim.world().find_by_name("ff");
    REQUIRE(ff);
    sim.submit(cmd::MoveTo{ff, {0, 0, 0}});
    for (int i = 0; i < 200; ++i) {
        sim.tick();
        if (sim.world().mover(ff)->actions.empty()) break;
    }
    const Vec3 end = sim.world().position(sim.world().slot(ff));
    CHECK(distance_xy(end, {0, 0, 0}) < 25.0f);
}

TEST_CASE("nav_mesh off-center vehicle footprint stays on the model instead of projecting in front") {
    using namespace oe::sim;
    auto map = flat_map();
    SimSetup setup;
    // Like AUBMP's RE1/RE2 trains: 3000 units long, centred at (-1941, 0) behind the origin.
    setup.vehicle_sizes["train.e4p"] = {3000.0f, 116.0f};
    setup.vehicle_centers["train.e4p"] = {-1941.0f, 0.0f};
    Simulation sim(map, setup);

    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "train.e4p", "train", {0, 0, 0}, 0, kNoPlayer});
    REQUIRE(sim.world().find_by_name("train"));

    // Walking on the +X side (in front of the train's origin, e.g. station concourse) must be free.
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "ff", {200, -200, 0}, 0, kHostPlayer});
    const ObjectId ff = sim.world().find_by_name("ff");
    REQUIRE(ff);
    sim.submit(cmd::MoveTo{ff, {200, 200, 0}});
    for (int i = 0; i < 300; ++i) {
        sim.tick();
        if (sim.world().mover(ff)->actions.empty()) break;
    }
    CHECK(distance_xy(sim.world().position(sim.world().slot(ff)), {200, 200, 0}) < 10.0f);

    // Walking across the actual train body at x = -1941 must steer around it.
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "ff_body", {-1941, -200, 0}, 0, kHostPlayer});
    const ObjectId ff_body = sim.world().find_by_name("ff_body");
    REQUIRE(ff_body);
    sim.submit(cmd::MoveTo{ff_body, {-1941, 200, 0}});
    for (int i = 0; i < 400; ++i) {
        sim.tick();
        const Vec3 p = sim.world().position(sim.world().slot(ff_body));
        const bool inside = p.x > -3441.0f && p.x < -441.0f && std::abs(p.y) < 58.0f;
        CHECK_FALSE(inside);
        if (sim.world().mover(ff_body)->actions.empty()) break;
    }
}
