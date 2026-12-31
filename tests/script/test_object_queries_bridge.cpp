// GameObject query functions (Distance, DistanceXY, GetPrototypeName, GetPrototypeFileName,
// GetSpeed, SetSpeed, IsIdle, IsWaiting, GetDestination, RelativeToWorldPosition, GetLookatDir)
// through the legacy script API against a bound oe::sim::Simulation.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at,
               float heading = 0.0f) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, heading, PlayerId{1}});
    return id;
}

const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

bool Near(float a, float b)
{
    float d = a - b;
    return d > -0.05f && d < 0.05f;
}

int CheckDistancesAndPrototypes()
{
    GameObject *a = Find("obj_a");
    GameObject *b = Find("obj_b");
    if (!a->IsValid() || !b->IsValid())
        return -1;

    // a=(0,0,0), b=(30,40,120): XY=50, 3D=130.
    if (!Near(a->DistanceXY(b), 50.0f))
        return -2;
    if (!Near(a->DistanceXY(*b), 50.0f))
        return -3;
    if (!Near(a->Distance(b), 130.0f))
        return -4;
    if (!Near(a->Distance(*b), 130.0f))
        return -5;
    if (!Near(a->Distance(30.0f, 40.0f, 120.0f), 130.0f))
        return -6;

    // Null / invalid return 0.
    GameObject invalid;
    if (!Near(a->Distance(NULL), 0.0f) || !Near(a->DistanceXY(NULL), 0.0f))
        return -7;
    if (!Near(invalid.Distance(b), 0.0f) || !Near(invalid.Distance(1.0f, 2.0f, 3.0f), 0.0f))
        return -8;

    // Prototypes.
    if (a->GetPrototypeFileName() != "mod:Prototypes/Vehicles/Fire Department/rw.e4p")
        return -9;
    if (a->GetPrototypeName() != "rw")
        return -10;
    if (b->GetPrototypeName() != "hydrant01")
        return -11;
    if (invalid.GetPrototypeName() != "" || invalid.GetPrototypeFileName() != "")
        return -12;

    return 1;
}

int CheckTransformAndLookat()
{
    GameObject *a = Find("rot_obj");
    if (!a->IsValid())
        return -1;

    // Positioned at (100, 200, 10), rotated +90 deg around Z (+X -> +Y, +Y -> -X).
    Vector dir = a->GetLookatDir();
    if (!Near(dir.x, 0.0f) || !Near(dir.y, 1.0f) || !Near(dir.z, 0.0f))
        return -2;

    float dx = 0.0f, dy = 0.0f, dz = 0.0f;
    a->GetLookatDir(dx, dy, dz);
    if (!Near(dx, 0.0f) || !Near(dy, 1.0f) || !Near(dz, 0.0f))
        return -3;

    // Relative (10, 5, 2) -> world (100 - 5, 200 + 10, 10 + 2) = (95, 210, 12).
    Vector rel(10.0f, 5.0f, 2.0f);
    Vector w = a->RelativeToWorldPosition(rel);
    if (!Near(w.x, 95.0f) || !Near(w.y, 210.0f) || !Near(w.z, 12.0f))
        return -4;

    return 1;
}

int CheckStateAndSpeed()
{
    GameObject *p = Find("mover");
    if (!p->IsValid())
        return -1;

    if (!p->IsIdle())
        return -2;
    if (p->IsWaiting())
        return -3;
    float gx = 1.0f, gy = 2.0f, gz = 3.0f;
    if (p->GetDestination(gx, gy, gz))
        return -4;
    if (!Near(gx, 1.0f) || !Near(gy, 2.0f) || !Near(gz, 3.0f))
        return -11;
    // The squad member would run, even though it is still standing.
    if (!Near(p->GetSpeed(), 4.0f))
        return -5;

    // Wait action: not idle, is waiting, no destination.
    p->PushActionWait(ACTION_NEWLIST, 2.0f);
    if (p->IsIdle() || !p->IsWaiting())
        return -6;
    if (p->GetDestination(gx, gy, gz))
        return -7;

    // Move action: not idle, not waiting, has destination.
    Vector dest(250.0f, 0.0f, 0.0f);
    p->PushActionMove(ACTION_NEWLIST, dest);
    if (p->IsIdle() || p->IsWaiting())
        return -8;
    // Check the return value and the output coordinates independently.
    if (p->GetDestination(gx, gy, gz))
        return -9;
    if (!Near(gx, 250.0f) || !Near(gy, 0.0f) || !Near(gz, 0.0f))
        return -10;

    p->SetSpeed(2.81f);
    if (!Near(p->GetSpeed(), 2.81f))
        return -11;
    return 1;
}

int CheckMovingSpeed()
{
    GameObject *p = Find("mover");
    if (!p->IsValid())
        return -1;
    return Near(p->GetSpeed(), 2.81f) ? 1 : -2;
}

int CheckWalkingSpeed()
{
    GameObject *p = Find("walker");
    if (!Near(p->GetSpeed(), 2.0f)) return -1;
    p->SetSpeed(2.81f);
    if (!Near(p->GetSpeed(), 1.405f)) return -2;
    GameObject *v = Find("obj_a");
    v->SetSpeed(2.81f);
    if (!Near(v->GetSpeed(), 2.81f)) return -3;
    return 1;
}

int CheckLoadedSpeed()
{
    GameObject *p = Find("mover");
    return Near(p->GetSpeed(), 2.1075f) ? 1 : -1;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: GameObject queries (distance, prototype, lookat, relative, state, speed)") {
    SimSetup setup;
    auto& crew = setup.units["crew"].person.emplace();
    crew.role = static_cast<std::int32_t>(PersonRole::Squad);
    crew.gender = 2; // AUBMP's child-sized responders use the same speed rules.
    setup.units["civilian"].person.emplace().role = static_cast<std::int32_t>(PersonRole::Civilian);
    Simulation sim(setup);
    spawn(sim, ObjectKind::Vehicle, "mod:Prototypes/Vehicles/Fire Department/rw.e4p", "obj_a", {0, 0, 0});
    spawn(sim, ObjectKind::Object, "base:Prototypes/Objects/Street/hydrant01.e4p", "obj_b", {30, 40, 120});
    spawn(sim, ObjectKind::Object, "", "rot_obj", {100, 200, 10}, std::numbers::pi_v<float> * 0.5f);
    const ObjectId mover = spawn(sim, ObjectKind::Person, "crew", "mover", {-500, 0, 0});
    spawn(sim, ObjectKind::Person, "civilian", "walker", {0, 500, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);

    auto sid_res = host.load_source("Scripts/Game/Command/object_queries_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    CHECK(call_int(host, sid, "CheckDistancesAndPrototypes") == 1);
    CHECK(call_int(host, sid, "CheckTransformAndLookat") == 1);
    CHECK(call_int(host, sid, "CheckWalkingSpeed") == 1);
    CHECK(call_int(host, sid, "CheckStateAndSpeed") == 1);

    const Mover* m = sim.world().mover(mover);
    REQUIRE(m != nullptr);
    for (int i = 0; i < 15; ++i) {
        sim.tick();
    }
    CHECK(m->speed == doctest::Approx(140.5f));
    CHECK(call_int(host, sid, "CheckMovingSpeed") == 1);
    sim.execute(cmd::SetEquipment{mover, model::kEquipShears});
    CHECK(call_int(host, sid, "CheckLoadedSpeed") == 1);

    host.set_simulation(nullptr);
}
