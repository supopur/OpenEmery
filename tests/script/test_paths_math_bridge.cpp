// Path, PathList, Math 3x3 matrix helpers, Input Ctrl/Shift modifiers, System GFX strings,
// and ScriptSerializer no-ops through the legacy script host.
#include "oe/model/map.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

model::Map make_path_map() {
    model::Map m;
    m.terrain.width = 9;
    m.terrain.height = 9;
    m.terrain.spacing = 64;
    m.terrain.origin = {-256, -256};
    m.terrain.heights.assign(9 * 9, 0.0f);

    model::MapEntity fwd;
    fwd.kind = model::MapEntityKind::Path;
    fwd.name = "Road_A";
    fwd.points = {{0, 0, 0}, {100, 0, 0}, {100, 100, 0}};
    fwd.path_mode = 0;
    fwd.extra.set("speed", 7.25f);
    m.entities.push_back(fwd);

    model::MapEntity back;
    back.kind = model::MapEntityKind::Path;
    back.name = "Road_Back";
    back.points = {{10, 20, 0}, {50, 20, 0}, {90, 20, 0}};
    back.path_mode = 1;
    m.entities.push_back(back);

    model::MapEntity loop;
    loop.kind = model::MapEntityKind::Path;
    loop.name = "Loop_Path";
    loop.points = {{0, 0, 0}, {200, 0, 0}, {200, 200, 0}, {0, 200, 0}};
    loop.path_mode = 2;
    m.entities.push_back(loop);

    model::MapEntity dup;
    dup.kind = model::MapEntityKind::Path;
    dup.name = "road_a";
    dup.points = {{500, 500, 0}, {600, 500, 0}};
    dup.path_mode = 0;
    m.entities.push_back(dup);

    return m;
}

const char* kScript = R"(
bool Near(float a, float b)
{
    float d = a - b;
    return d > -0.01f && d < 0.01f;
}

int CheckPaths()
{
    // Mission 15 gathers routes by prefix, then turns the matching actors into paths.
    ActorList actors = Game::GetActors(ACTOR_PATH);
    if (actors.GetNumActors() != 4) return -30;
    Actor *route = actors.GetActor(1);
    if (!route->IsValid() || route->GetType() != ACTOR_PATH) return -31;
    if (!route->HasNamePrefix("road")) return -32;
    Actor same = Game::GetActor(route->GetID());
    if (!same.HasName("Road_Back")) return -33;
    Vector origin = same.GetPosition();
    if (!Near(origin.x, 90.0f)) return -34;
    Path fromActor(route);
    if (fromActor.GetNumPoints() != 3) return -35;
    ActorList named = Game::GetActors("road_a");
    if (named.GetNumActors() != 2) return -36;

    PathList empty;
    if (empty.GetNumPaths() != 0) return -1;
    if (empty.GetPath(0)->IsValid()) return -2;

    PathList missing("does_not_exist");
    if (missing.GetNumPaths() != 0) return -3;

    // Case-insensitive match picks both Road_A and road_a.
    PathList roads("ROAD_A");
    if (roads.GetNumPaths() != 2) return -4;

    Path *p0 = roads.GetPath(0);
    if (!p0->IsValid()) return -5;
    if (p0->GetNumPoints() != 3) return -6;
    if (p0->GetPointID(0) != 0 || p0->GetPointID(2) != 2) return -7;
    if (p0->GetPointID(-1) != -1 || p0->GetPointID(3) != -1) return -8;

    Vector pt1 = p0->GetPoint(1);
    if (!Near(pt1.x, 100.0f) || !Near(pt1.y, 0.0f) || !Near(pt1.z, 0.0f)) return -9;

    Vector start = p0->GetStartPosition();
    if (!Near(start.x, 0.0f) || !Near(start.y, 0.0f)) return -10;

    // Point (50, 30, 0) is 30 units from segment (0,0)-(100,0).
    if (!Near(p0->GetDistance(Vector(50.0f, 30.0f, 0.0f)), 30.0f)) return -11;
    // Nearest vertex to (95, 10, 0) is index 1 at (100, 0, 0).
    if (p0->GetNearestPointIndex(Vector(95.0f, 10.0f, 0.0f)) != 1) return -12;
    Vector np = p0->GetNearestPoint(Vector(95.0f, 10.0f, 0.0f));
    if (!Near(np.x, 100.0f) || !Near(np.y, 10.0f)) return -13;
    if (!Near(p0->GetPathSpeed(), 7.25f)) return -14;
    if (!Near(roads.GetPath(1)->GetPathSpeed(), 5.f)) return -22;

    // Out-of-bounds path is invalid.
    if (roads.GetPath(2)->IsValid()) return -15;
    if (roads.GetPath(-1)->IsValid()) return -16;
    if (!Near(roads.GetPath(2)->GetPathSpeed(), 0.0f)) return -17;

    // Backward path starts at its last point.
    PathList backs("Road_Back");
    if (backs.GetNumPaths() != 1) return -18;
    Vector bstart = backs.GetPath(0)->GetStartPosition();
    if (!Near(bstart.x, 90.0f) || !Near(bstart.y, 20.0f)) return -19;

    // Loop path includes closing segment (0,200)-(0,0): distance from (-10, 100, 0) is 10.
    PathList loops("Loop_Path");
    if (loops.GetNumPaths() != 1) return -20;
    if (!Near(loops.GetPath(0)->GetDistance(Vector(-10.0f, 100.0f, 0.0f)), 10.0f)) return -21;

    return 1;
}

int QueuePatrol()
{
    GameObjectList list("patrol");
    GameObject *unit = list.GetObject(0);
    if (unit->HasObjectPath(NULL)) return -1;
    if (unit->HasArrived("ROAD_A", 0.0f) || unit->HasArrived("Road_Back")) return -8;
    if (unit->HasArrived("Road_A", -1.0f) || unit->HasArrived("absent")) return -9;
    unit->SetObjectPath("Road_A", 4.0f, false);
    if (!unit->HasObjectPath(NULL) || !unit->HasObjectPath("road_a")) return -2;
    if (unit->IsForwardOnPath() || !Near(unit->GetCurrentPathSpeed(), 4.0f)) return -3;
    unit->SetCurrentPathSpeed(27.0f);
    if (unit->IsForwardOnPath() || !Near(unit->GetCurrentPathSpeed(), 27.0f)) return -10;
    unit->RemoveObjectPath();
    unit->SetCurrentPathSpeed(33.0f);
    if (!Near(unit->GetCurrentPathSpeed(), 33.0f)) return -11;
    if (unit->HasObjectPath(NULL)) return -4;
    unit->SetSpeed(1.0f);
    unit->PushActionWait(ACTION_NEWLIST, 0.15f);
    unit->PushActionUsePath(ACTION_APPEND, "nowhere", 9.0f, true);
    if (!Near(unit->GetSpeed(), 1.0f)) return -5;
    PathList paths("road_a");
    unit->PushActionUsePath(ACTION_APPEND, paths.GetPath(1), false, 2.0f);
    if (!unit->HasObjectPath(NULL) || !unit->HasObjectPath("ROAD_A")) return -6;
    Path path = unit->GetObjectPath();
    if (path.GetNumPoints() != 2 || !Near(unit->GetSpeed(), 1.0f)) return -7;
    return 1;
}

int CheckElsewhere()
{
    GameObjectList list("patrol");
    GameObject *unit = list.GetObject(0);
    if (unit->IsPathPaused()) return -3;
    unit->SetPausePath(true);
    if (!unit->IsPathPaused()) return -4;
    unit->SetCurrentPathSpeed(unit->GetCurrentPathSpeed() + 2.0f, false);
    if (!Near(unit->GetCurrentPathSpeed(), 4.0f)) return -2;
    if (!list.GetObject(0)->HasArrived("Loop_Path", 1000.0f)) return -1;
    return 1;
}

int CheckMath()
{
    float m90[9];
    Math::EulerToMatrix(90.0f, 0.0f, 0.0f, m90);
    float x = 1.0f, y = 0.0f, z = 0.0f;
    Math::RotateVector(x, y, z, m90);
    if (!Near(x, 0.0f) || !Near(y, 1.0f) || !Near(z, 0.0f)) return -1;

    // Composing two 90-deg Z rotations yields 180-deg Z rotation.
    float m180[9];
    Math::EulerToMatrix(90.0f, 0.0f, 0.0f, m180);
    Math::MultiplyMatrices(m180, m90);
    x = 10.0f; y = 0.0f; z = 0.0f;
    Math::RotateVector(x, y, z, m180);
    if (!Near(x, -10.0f) || !Near(y, 0.0f) || !Near(z, 0.0f)) return -2;

    // Pitch +90 deg around Y maps +X to -Z.
    float mp[9];
    Math::EulerToMatrix(0.0f, 90.0f, 0.0f, mp);
    x = 1.0f; y = 0.0f; z = 0.0f;
    Math::RotateVector(x, y, z, mp);
    if (!Near(x, 0.0f) || !Near(y, 0.0f) || !Near(z, -1.0f)) return -3;

    // Roll +90 deg around X maps +Y to +Z.
    float mr[9];
    Math::EulerToMatrix(0.0f, 0.0f, 90.0f, mr);
    x = 0.0f; y = 1.0f; z = 0.0f;
    Math::RotateVector(x, y, z, mr);
    if (!Near(x, 0.0f) || !Near(y, 0.0f) || !Near(z, 1.0f)) return -4;

    return 1;
}

int CheckModifiers()
{
    int mask = 0;
    if (Input::LCtrlPressed()) mask |= 1;
    if (Input::RCtrlPressed()) mask |= 2;
    if (Input::RShiftPressed()) mask |= 4;
    return mask;
}

int CheckGfxStrings()
{
    const char *vendor = System::GetGFXVendorString();
    const char *renderer = System::GetGFXRendererString();
    const char *ext = System::GetGFXExtensionsString();
    if (!vendor || StrCompare(vendor, "OpenEmery") != 0) return -1;
    if (!renderer || StrCompare(renderer, "OpenEmery") != 0) return -2;
    if (!ext || !StrFind(ext, "shading_language")) return -3;
    if (!StrFind(ext, "fragment_shader")) return -4;
    if (!StrFind(ext, "vertex_buffer_object")) return -5;
    return 1;
}

int CheckSerializer()
{
    ScriptSerializer ser;
    GameDialog dialog;
    if (ser.Write(dialog) != 1 || ser.Read(dialog) != 1) return -50;
    int iv = 42;
    unsigned int uv = 7;
    long lv = 99;
    float fv = 3.5f;
    char cv = 'A';
    unsigned char ucv = 5;
    unsigned short usv = 12;
    bool bv = true;
    Vector vv(1.0f, 2.0f, 3.0f);
    Path p;
    PathList pl;
    Actor a;

    if (ser.Write("hello") != 1) return -1;
    if (ser.Write(iv) != 1) return -2;
    if (ser.Write(uv) != 1) return -3;
    if (ser.Write(lv) != 1) return -4;
    if (ser.Write(fv) != 1) return -5;
    if (ser.Write(cv) != 1) return -6;
    if (ser.Write(ucv) != 1) return -7;
    if (ser.Write(usv) != 1) return -8;
    if (ser.Write(bv) != 1) return -9;
    if (ser.Write(vv) != 1) return -10;
    if (ser.Write(p) != 1) return -11;
    if (ser.Write(pl) != 1) return -12;
    if (ser.Write(a) != 1) return -13;

    if (ser.Read(iv) != 1 || iv != 42) return -14;
    if (ser.Read(uv) != 1 || uv != 7) return -15;
    if (ser.Read(lv) != 1 || lv != 99) return -16;
    if (ser.Read(fv) != 1 || !Near(fv, 3.5f)) return -17;
    if (ser.Read(cv) != 1 || cv != 'A') return -18;
    if (ser.Read(ucv) != 1 || ucv != 5) return -19;
    if (ser.Read(usv) != 1 || usv != 12) return -20;
    if (ser.Read(bv) != 1 || bv != true) return -21;
    if (ser.ReadBool() != false) return -22;
    if (ser.Read(vv) != 1 || !Near(vv.x, 1.0f)) return -23;
    if (ser.Read(p) != 1) return -24;
    if (ser.Read(pl) != 1) return -25;
    if (ser.Read(a) != 1) return -26;
    return 1;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE(r);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("simulation: Simulation::paths exposes loaded map paths") {
    const Simulation sim(make_path_map(), SimSetup{});
    REQUIRE(sim.paths().size() == 4);
    CHECK(sim.paths()[0].name == "Road_A");
    CHECK(sim.paths()[0].mode == 0);
    CHECK(sim.paths()[0].points.size() == 3);
    CHECK(sim.paths()[1].name == "Road_Back");
    CHECK(sim.paths()[1].mode == 1);
    CHECK(sim.paths()[2].name == "Loop_Path");
    CHECK(sim.paths()[2].mode == 2);
}

TEST_CASE("script: assigned paths and queued patrols preserve identity, speed and direction") {
    Simulation sim(make_path_map(), SimSetup{});
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "patrol", {600, 500, 0}, 0, PlayerId{1}});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    const auto sid = (*host)->load_source("patrol.script", kScript);
    REQUIRE(sid);
    REQUIRE(call_int(**host, *sid, "QueuePatrol") == 1);
    for (int tick = 0; tick < 8; ++tick) {
        sim.tick();
    }
    const auto* mover = sim.world().mover(id);
    REQUIRE(mover != nullptr);
    CHECK(mover->params.max_speed == doctest::Approx(100.0f));
    CHECK(mover->path_direction == -1);
    REQUIRE_FALSE(mover->route.empty());
    CHECK(mover->route.back().position.x == doctest::Approx(500.0f));
    CHECK(call_int(**host, *sid, "CheckElsewhere") == 1);
    CHECK(mover->params.max_speed == doctest::Approx(200.0f));
    CHECK(mover->path_paused);
    CHECK(mover->path_direction == -1);
    REQUIRE_FALSE(mover->route.empty());
    CHECK(mover->route.back().position.x == doctest::Approx(500.0f));
}

TEST_CASE("script: Path, PathList, Math matrices, Input modifiers, GFX strings and ScriptSerializer") {
    Simulation sim(make_path_map(), SimSetup{});
    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);

    auto sid_res = host.load_source("Scripts/Game/Command/paths_math_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    CHECK(call_int(host, sid, "CheckPaths") == 1);
    CHECK(call_int(host, sid, "CheckMath") == 1);
    CHECK(call_int(host, sid, "CheckGfxStrings") == 1);
    CHECK(call_int(host, sid, "CheckSerializer") == 1);

    set_left_ctrl(false);
    set_right_ctrl(false);
    set_right_shift(false);
    CHECK(call_int(host, sid, "CheckModifiers") == 0);

    set_left_ctrl(true);
    CHECK(call_int(host, sid, "CheckModifiers") == 1);
    set_right_ctrl(true);
    CHECK(call_int(host, sid, "CheckModifiers") == 3);
    set_right_shift(true);
    CHECK(call_int(host, sid, "CheckModifiers") == 7);
    set_left_ctrl(false);
    set_right_ctrl(false);
    set_right_shift(false);
    CHECK(call_int(host, sid, "CheckModifiers") == 0);

    host.set_simulation(nullptr);
}

TEST_CASE("script: a track vehicle starts from a Path handle and keeps its speed setting") {
    Simulation sim(make_path_map(), SimSetup{});
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "engine", {}, 0, kNoPlayer});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    const auto sid = (*host)->load_source("rail.script", R"(
int Launch()
{
    VehicleList engines("engine");
    Vehicle *v = engines.GetVehicle(0);
    v->SetTerrain(TERRAIN_TRACKVEHICLE);
    v->SetSpeed(4.0f);
    if ((int)v->GetSpeed() == 4)
        PathList routes("Road_A");
    else
        PathList routes("Road_Back");
    Path rail = routes.GetPath(0);
    rail.SetOnFinishDeleteObject(false);
    v->SetObjectPath(&rail, 8.0f, true);
    return 1;
}
int Brake()
{
    VehicleList engines("engine");
    engines.GetVehicle(0)->SetCurrentPathSpeed(0.f, -3.f);
    return 1;
}
int ResumeTrack()
{
    VehicleList engines("engine");
    engines.GetVehicle(0)->SetCurrentPathSpeed(4.f, 0.f);
    return 1;
}
int Speeds()
{
    VehicleList engines("engine");
    Vehicle *v = engines.GetVehicle(0);
    return (int)v->GetSpeed() * 10 + (int)v->GetCurrentPathSpeed();
}
)");
    REQUIRE(sid);
    REQUIRE(call_int(**host, *sid, "Launch") == 1);
    sim.tick();
    CHECK(sim.world().position(sim.world().slot(id)).x == doctest::Approx(20));
    CHECK(call_int(**host, *sid, "Speeds") == 48);
    REQUIRE(call_int(**host, *sid, "Brake") == 1);
    for (int expected : {45, 42, 40}) {
        sim.tick();
        CHECK(call_int(**host, *sid, "Speeds") == expected);
    }
    const auto stopped = sim.world().position(sim.world().slot(id)).x;
    sim.tick();
    CHECK(sim.world().position(sim.world().slot(id)).x == stopped);
    REQUIRE(call_int(**host, *sid, "ResumeTrack") == 1);
    sim.tick();
    CHECK(sim.world().position(sim.world().slot(id)).x > stopped);
}

TEST_CASE("script: helicopter flight joins two path segments in waypoint order") {
    Simulation sim(make_path_map(), SimSetup{});
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "helicopter", {}, 0, kNoPlayer});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    const auto sid = (*host)->load_source("flight.script", R"(
int Fly()
{
    VehicleList helicopters("helicopter");
    Vehicle *v = helicopters.GetVehicle(0);
    PathList routes("Road_A");
    Path a = routes.GetPath(0);
    Path b = routes.GetPath(1);
    v->PushActionFlyTo(ACTION_NEWLIST, &a, a.GetPointID(1), a.GetPointID(2));
    v->PushActionFlyTo(ACTION_APPEND, &b);
    v->PushActionFlyTo(ACTION_NEWLIST, &b, 0, 3);
    return 1;
}
)");
    REQUIRE(sid);
    REQUIRE(call_int(**host, *sid, "Fly") == 1);
    const auto& actions = sim.world().mover(id)->actions;
    REQUIRE(actions.size() == 4);
    for (const auto& action : actions) {
        CHECK(action.type == Action::Type::Fly);
        CHECK_FALSE(action.land);
    }
    CHECK(actions[0].target == sim.paths()[0].points[1]);
    CHECK(actions[1].target == sim.paths()[0].points[2]);
    CHECK(actions[2].target == sim.paths()[3].points[0]);
    CHECK(actions[3].target == sim.paths()[3].points[1]);
}

TEST_CASE("script: arrival and start positions use directional lanes for all path modes") {
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    const auto sid = (*host)->load_source("lane.script", R"(
int AtGoal()
{
    GameObjectList people("walker");
    return people.GetObject(0)->HasArrived("lane", 5.f) ? 1 : 0;
}
int Inspect()
{
    PathList paths("lane");
    Path *p = paths.GetPath(0);
    Vector first = p->GetPoint(0);
    Vector start = p->GetStartPosition();
    Vector projection = p->GetNearestPoint(Vector(40.f, 3.f, 9.f));
    if (first.y != -10.f || projection.x != 40.f || projection.y != 0.f) return -1;
    return (int)start.x + (int)start.y;
}
int Reverse()
{
    GameObjectList people("walker");
    people.GetObject(0)->SetObjectPath("lane", 2.f, false);
    return 1;
}
)");
    REQUIRE(sid);
    for (unsigned mode : {0u, 1u, 2u, 3u}) {
        auto map = make_path_map();
        auto& lane = map.entities.front();
        lane.name = "lane";
        lane.path_mode = mode;
        lane.points = {{0, 0, 0}, {100, 0, 0}};
        lane.widths = {10};
        if (mode == 2) {
            // Keep the first corner straight so the same offsets apply.
            lane.points.push_back({100, 100, 0});
            lane.points.push_back({-100, 100, 0});
            lane.points.push_back({-100, 0, 0});
            lane.widths.resize(5, 10);
        }
        Simulation sim(map, SimSetup{});
        (*host)->set_simulation(&sim);
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "walker", {}, 0, kNoPlayer});
        CHECK(call_int(**host, *sid, "Inspect") == (mode == 1 ? 110 : -10));
        for (const bool forward : {true, false}) {
            if (!forward) REQUIRE(call_int(**host, *sid, "Reverse") == 1);
            const bool end = mode == (forward ? 0u : 1u);
            const float x = end ? 100.f : 0.f;
            const float y = end ? -10.f : 10.f;
            sim.execute(cmd::SetPosition{id, {x + 5, y, 300}});
            CHECK(call_int(**host, *sid, "AtGoal") == 1);
            sim.execute(cmd::SetPosition{id, {x + 6, y, 300}});
            CHECK(call_int(**host, *sid, "AtGoal") == 0);
        }
        (*host)->set_simulation(nullptr);
    }
}
