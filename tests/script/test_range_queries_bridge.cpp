// Range, spatial, and reachability queries through the legacy script API against oe::sim::Simulation.
#include "oe/model/map.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* name, Vec3 at, float radius_xy = 0.0f) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, "", name, at, 0, PlayerId{1}});
    if (radius_xy > 0.0f) {
        // Spawn gives Person/Vehicle default MoverParams, but explicit radius_xy tests use World::create
        // when needed; for regular objects this helper suffices.
    }
    return id;
}

model::Map make_test_map() {
    model::Map m;
    m.terrain.width = 9;
    m.terrain.height = 9;
    m.terrain.spacing = 512.0f; // 4096 x 4096 centered at [-2048, 2048]
    m.terrain.origin = {-2048.0f, -2048.0f};
    m.terrain.heights.assign(9 * 9, 0.0f);
    m.cell_grid.assign(256 * 256, 0); // land everywhere
    // Mark right strip (cols >= 224 => x >= 1536) as outside (255).
    for (std::size_t r = 0; r < 256; ++r) {
        for (std::size_t c = 224; c < 256; ++c) {
            m.cell_grid[r * 256 + c] = 255;
        }
    }
    model::MapEntity road;
    road.kind = model::MapEntityKind::Street;
    road.name = "main_road";
    road.widths = {100.0f, 0.0f};
    road.points = {{-1000.0f, 0.0f, 0.0f}, {1000.0f, 0.0f, 0.0f}};
    m.entities.push_back(std::move(road));
    return m;
}

const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int CheckWithNameInRange()
{
    GameObject *caller = Find("caller");
    if (!caller->IsValid()) return -1;
    GameObjectList l = caller->GetObjectsWithNameInRange(1500.0f, "alpha", ACTOR_VEHICLE | ACTOR_OBJECT);
    if (l.GetNumObjects() != 2) return -2;
    if (!l.GetObject(0)->HasName("alpha")) return -3;
    if (caller->DistanceXY(l.GetObject(0)) > caller->DistanceXY(l.GetObject(1))) return -4;
    return 1;
}

int CheckClosestInRange()
{
    GameObject *caller = Find("caller");
    GameObject closest = caller->GetClosestObjectInRange(2000.0f, ACTOR_VEHICLE);
    if (!closest.IsValid() || !closest.HasName("veh_near")) return -1;

    GameObject band = caller->GetClosestObjectInRange(2000.0f, 600.0f, ACTOR_VEHICLE);
    if (!band.IsValid() || !band.HasName("veh_far")) return -2;

    GameObject none = caller->GetClosestObjectInRange(100.0f, ACTOR_VEHICLE);
    if (none.IsValid()) return -3;
    return 1;
}

int CheckCommandInRange()
{
    GameObject *caller = Find("caller");
    if (!caller->IsCommandInRange(500.0f)) return -1;
    if (caller->IsCommandInRange(100.0f)) return -2;
    return 1;
}

int CheckCanStopAction()
{
    GameObject *mover = Find("veh_near");
    if (mover->CanStopAction()) return -1; // idle initially
    mover->PushActionWait(ACTION_NEWLIST, 5.0f);
    if (!mover->CanStopAction()) return -2;
    return 1;
}

int CheckFindFreePosition()
{
    GameObject *caller = Find("caller");
    Vector p = caller->GetPosition();
    if (!Game::FindFreePosition(caller, p, 300.0f)) return -1;
    // Another person sits at (0,0,0), so p must move away from (0,0) or stay free if caller is at (0,0).
    // Here "blocker" is at (1000, 0, 0): searching at (1000, 0, 0) must shift away from blocker.
    Vector blocked(1000.0f, 0.0f, 0.0f);
    if (Game::FindFreePosition(caller, blocked, 1.0f)) return -4;
    if (Game::FindAvailablePosition(caller, blocked, 0.0f, true)) return -5;
    if (!Game::FindAvailablePosition(caller, blocked, 0.0f, false)) return -6;
    if (!Game::FindFreePosition(caller, blocked, 300.0f)) return -2;
    float dx = blocked.x - 1000.0f;
    float dy = blocked.y;
    if (dx * dx + dy * dy < 1.0f) return -3;
    return 1;
}

int CheckPotentialCollisions()
{
    GameObject *caller = Find("caller");
    ActorList hits;
    if (!Game::GetPotentialCollisions(caller, hits, 350.0f, ACTOR_VEHICLE)) return -1;
    if (hits.GetNumActors() != 1) return -2;
    if (!hits.GetActor(0)->HasName("veh_near")) return -3;

    ActorList none;
    if (Game::GetPotentialCollisions(caller, none, 50.0f, ACTOR_VEHICLE)) return -4;

    // Invalid actor or margin must clear an already populated out_list.
    if (Game::GetPotentialCollisions(NULL, hits, 100.0f, ACTOR_VEHICLE)) return -5;
    if (hits.GetNumActors() != 0) return -6;
    if (!Game::GetPotentialCollisions(caller, hits, 350.0f, ACTOR_VEHICLE) || hits.GetNumActors() != 1) return -7;
    if (Game::GetPotentialCollisions(caller, hits, -1.0f, ACTOR_VEHICLE)) return -8;
    if (hits.GetNumActors() != 0) return -9;
    return 1;
}

int CheckWaterQueries()
{
    GameObject *caller = Find("boat");
    Vector pos(0, 0, 200);
    if (!Game::IsWater(pos) || Game::IsWater(pos, false)) return -1;
    if (!Game::FindFreePosition(caller, pos, 0.0f)) return -2;
    if (pos.z != 120 || !Game::IsWater(pos, false)) return -3;
    Vehicle boat(caller);
    Vector reachable;
    if (!boat.FindReachablePosition(Find("near"), reachable)) return -4;
    if (reachable.z != 120) return -5;
    if (boat.FindReachablePosition(Find("other_lake"), reachable)) return -6;
    return 1;
}

int CheckMapQueries()
{
    GameObject *inside = Find("inside_person");
    GameObject *outside = Find("outside_person");
    if (!inside->IsInsideMap()) return -1;
    if (outside->IsInsideMap()) return -2;
    Vector farAway(100000.0f, 0.0f, 0.0f);
    if (Game::FindFreePosition(inside, farAway, 1.0e20f)) return -9;
    if (Game::FindAvailablePosition(inside, farAway, 1.0e20f, true)) return -10;
    if (farAway.x != 100000.0f) return -11;

    GameObject *veh = Find("road_veh");
    Vector vpos(200.0f, 300.0f, 0.0f);
    if (!Game::FindAvailablePosition(veh, vpos, 500.0f, true)) return -3;
    if (Math::fabs(vpos.y) > 10.0f) return -4; // snapped onto main_road at y=0

    Vehicle v(veh);
    GameObject *target = Find("road_target");
    Vector rpos;
    if (!v.FindReachablePosition(target, rpos)) return -5;
    if (Math::fabs(rpos.y) > 10.0f || Math::fabs(rpos.x - 600.0f) > 10.0f) return -6;

    float rx = 0.0f, ry = 0.0f, rz = 0.0f;
    if (!v.FindReachablePosition(target, rx, ry, rz)) return -7;
    if (Math::fabs(rx - rpos.x) > 1.0f || Math::fabs(ry - rpos.y) > 1.0f) return -8;
    return 1;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: range, collision, stop, command-range and free position queries") {
    Simulation sim(SimSetup{});
    spawn(sim, ObjectKind::Person, "caller", {0, 0, 0});
    spawn(sim, ObjectKind::Vehicle, "veh_near", {300, 0, 0});
    const ObjectId hidden_near = spawn(sim, ObjectKind::Vehicle, "alpha", {100, 0, 0});
    sim.execute(cmd::SetHidden{hidden_near, true});
    spawn(sim, ObjectKind::Vehicle, "veh_far", {900, 0, 0});
    spawn(sim, ObjectKind::Object, "alpha", {500, 0, 0});
    spawn(sim, ObjectKind::Vehicle, "alpha", {1200, 0, 0});
    spawn(sim, ObjectKind::Person, "alpha", {200, 0, 0}); // excluded by ACTOR_VEHICLE | ACTOR_OBJECT
    spawn(sim, ObjectKind::Person, "blocker", {1000, 0, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/Command/range_queries_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    CHECK(call_int(host, sid, "CheckWithNameInRange") == 1);
    CHECK(call_int(host, sid, "CheckClosestInRange") == 1);

    // Command position at (300, 0, 0): distance from caller (0,0,0) is 300.
    set_command_position({300, 0, 0});
    CHECK(call_int(host, sid, "CheckCommandInRange") == 1);
    set_command_position({600, 0, 0});
    CHECK(call_int(host, sid, "CheckCommandInRange") == -1);

    CHECK(call_int(host, sid, "CheckCanStopAction") == 1);
    CHECK(call_int(host, sid, "CheckFindFreePosition") == 1);
    CHECK(call_int(host, sid, "CheckPotentialCollisions") == 1);

    host.set_simulation(nullptr);
}

TEST_CASE("script: water placement height and disconnected lakes") {
    auto map = make_test_map();
    map.entities.clear();
    model::TerrainTypes types;
    auto& deep = types.types.emplace_back();
    deep.name = "Deep Water";
    deep.speed[static_cast<std::size_t>(MoverClass::Boat)] = 1;
    for (const float x : {-500.f, 1000.f}) {
        model::MapEntity lake;
        lake.kind = model::MapEntityKind::VirtualObject;
        lake.reference = deep.name;
        lake.bounds = Aabb{{x - 700, -600, 0}, {x + 700, 600, 200}};
        lake.area.emplace().points = {{x - 700, -600, 120}, {x + 700, -600, 120},
                                      {x + 700, 600, 120}, {x - 700, 600, 120}};
        map.entities.push_back(lake);
        lake.kind = model::MapEntityKind::Liquid;
        map.entities.push_back(lake);
    }
    SimSetup setup;
    setup.terrain_types = &types;
    setup.units["vessel"].mover_class = MoverClass::Boat;
    Simulation sim(map, setup);
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "vessel", "boat", {-700, 0, 120}, 0, PlayerId{1}});
    spawn(sim, ObjectKind::Object, "near", {-200, 0, 120});
    spawn(sim, ObjectKind::Object, "other_lake", {1000, 0, 120});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("Scripts/Game/Command/water_queries.script", kScript);
    REQUIRE(sid);
    CHECK(call_int(**host, *sid, "CheckWaterQueries") == 1);
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script: IsInsideMap, FindAvailablePosition and Vehicle::FindReachablePosition on map") {
    const model::Map map = make_test_map();
    Simulation sim(map, SimSetup{});
    spawn(sim, ObjectKind::Person, "inside_person", {0, 0, 0});
    spawn(sim, ObjectKind::Person, "outside_person", {1800, 0, 0});
    spawn(sim, ObjectKind::Vehicle, "road_veh", {-500, 0, 0});
    spawn(sim, ObjectKind::Object, "road_target", {600, 250, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/Command/range_queries_map_test.script", kScript);
    REQUIRE(sid_res);

    CHECK(call_int(host, *sid_res, "CheckMapQueries") == 1);

    host.set_simulation(nullptr);
}
