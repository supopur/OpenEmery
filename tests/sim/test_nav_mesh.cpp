#include "oe/sim/nav_mesh.hpp"

#include "../../src/sim/src/nav_mesh_coordinates.hpp"
#include "oe/sim/nav_grid.hpp"
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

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
    CHECK(sim.world().mover(id)->route.empty());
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

TEST_CASE("nav_mesh a walker stranded beyond the snap radius can walk straight out") {
    using namespace oe::sim;
    Simulation sim(flat_map(), SimSetup{});
    sim.submit(cmd::Spawn{ObjectKind::Person, "", "stranded", {-1500, 256, -32}, 0, kNoPlayer});
    sim.tick();
    const auto id = sim.world().find_by_name("stranded");
    sim.submit(cmd::MoveTo{id, west});
    sim.tick();
    const auto* mover = sim.world().mover(id);
    REQUIRE(mover);
    REQUIRE(mover->route.size() == 2);
    CHECK(mover->route.back().position.x == west.x);
    CHECK(sim.world().position(mover->slot).x > -1500);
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
    CHECK_FALSE(mesh.set_area_terrain(gate, "missing"));
    CHECK(mesh.rebuild_dirty_tiles() == 0);
    REQUIRE(mesh.set_area_terrain(gate, "closed"));
    CHECK(mesh.rebuild_dirty_tiles() == 2);
    CHECK_FALSE(mesh.find_path(squad, west, east, scratch, path));
    CHECK(mesh.area_at(8, 256) == 4);
    REQUIRE(mesh.set_area_terrain(gate, "Open"));
    CHECK(mesh.rebuild_dirty_tiles() == 2);
    CHECK(mesh.area_at(8, 256) == NavGrid::kRoad);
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
    CHECK(sim.world().mover(id)->route.empty());
    sim.submit(cmd::SetAreaTerrain{0, "Open"});
    sim.submit(cmd::MoveTo{id, east});
    sim.tick();
    CHECK_FALSE(sim.world().mover(id)->route.empty());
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
        return !sim.world().mover(id)->route.empty();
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
