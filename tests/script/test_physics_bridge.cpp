// Legacy physics functions against a bound oe::sim::Simulation: a script switches physics on, throws,
// pushes, freezes and asks (docs/sim.md, "Physics").
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int Start()
{
    GameObject *o = Find("crate");
    if (o->IsPhysicsSimulationEnabled()) return -1;
    if (o->GetPhysicsMass() != 0.f) return -2;
    o->EnablePhysics();
    if (o->IsPhysicsSimulationEnabled()) return -3;
    if (!o->EnablePhysicsSimulation(true)) return -4;
    if (!o->IsPhysicsSimulationEnabled()) return -5;
    if (o->GetPhysicsMass() <= 0.f) return -6;
    o->SetPhysicsFriction(0.9f);
    o->SetCollisionMode(PHYSIC_COLLISION_ALL);
    o->EnableOnContactCallback(true);
    if (!o->ActivateOBBCollision()) return -7;
    o->SetPhysicsVelocity(300.f, 0.f, 0.f);
    Vector v;
    if (!o->GetPhysicsLinearVelocity(0, v)) return -8;
    if (v.x < 290.f) return -9;
    if (o->IsPhysicsFreezed()) return -10;
    if (o->IsPhysicsObjectFloating()) return -11;
    return 1;
}

int Freeze()
{
    GameObject *o = Find("crate");
    if (!o->FreezePhysics()) return -1;
    if (!o->IsPhysicsFreezed()) return -2;
    return 1;
}

int Unfreeze()
{
    GameObject *o = Find("crate");
    if (!o->UnfreezePhysics()) return -1;
    if (o->IsPhysicsFreezed()) return -2;
    o->ApplyForce(1, o->GetPosition(), Vector(0.f, -500000.f, 0.f));
    o->ApplyForce(0, o->GetPosition(), Vector(0.f, 100000.f, 0.f));
    return 1;
}

int Place()
{
    GameObject *o = Find("crate");
    Vector p(5000.f, 5000.f, 1000.f);
    if (!o->SetPhysicsPosition(p)) return -1;
    Vector q;
    if (!o->GetPhysicsPosition(q)) return -2;
    if (q.x < 4990.f || q.x > 5010.f) return -3;
    if (o->CheckCollision(Vector(5000.f, 5000.f, -50.f)) == false) return -4;
    if (o->CheckCollision(Vector(5000.f, 5000.f, 2000.f))) return -5;
    return 1;
}

int Off()
{
    GameObject *o = Find("crate");
    o->DisablePhysicsSimulation(false);
    if (o->IsPhysicsSimulationEnabled()) return -1;
    o->DisablePhysics();
    if (o->GetPhysicsMass() != 0.f) return -2;
    Vector q;
    if (o->GetPhysicsPosition(q)) return -3;
    return 1;
}

int Plain()
{
    GameObject *o = Find("plain");
    if (o->FreezePhysics()) return -1;
    if (o->SetPhysicsPosition(Vector(0.f, 0.f, 0.f))) return -2;
    return o->StartPhysicsEvent(1) ? -3 : 1;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: physics functions switch bodies on, move and query them") {
    Simulation sim{SimSetup{}};
    const ObjectId crate = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "crate", {0, 0, 300}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "plain", {2000, 0, 0}, 0, kNoPlayer});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/physics_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    CHECK(call_int(host, sid, "Start") == 1);
    for (int i = 0; i < 10; ++i) {
        sim.tick();
    }
    CHECK(sim.world().position(sim.world().slot(crate)).x > 100);

    CHECK(call_int(host, sid, "Freeze") == 1);
    const Vec3 held = sim.world().position(sim.world().slot(crate));
    for (int i = 0; i < 10; ++i) {
        sim.tick();
    }
    CHECK(sim.world().position(sim.world().slot(crate)).x == doctest::Approx(held.x));

    CHECK(call_int(host, sid, "Unfreeze") == 1);
    for (int i = 0; i < 10; ++i) {
        sim.tick();
    }
    CHECK(sim.world().position(sim.world().slot(crate)).y > 10); // the force pushed it sideways

    CHECK(call_int(host, sid, "Place") == 1);
    CHECK(call_int(host, sid, "Off") == 1);
    CHECK(call_int(host, sid, "Plain") == 1);
}
