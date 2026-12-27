// OpenEmery's OEPhysics, OEDamage and OETrapped namespaces, the OEEvent reads of a vehicle
// impact and the OEQuery functions for placing vehicles, from a script against a bound
// oe::sim::Simulation. Calls every function of physics.json, damage.json and trapped.json.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <numbers>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
int g_impacts = 0;
int g_dented = 0;
int g_pushed = 0;
int g_rest = 0;

GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

void OnImpact(GameObject *Obj, int Sub, int User)
{
    g_impacts++;
    Vector point = OEEvent::GetPoint();
    Vector into = OEEvent::GetDirection();
    if (OEEvent::GetFloat() < 60.0f || (into.x == 0.0f && into.y == 0.0f)) return;
    if (OEDamage::Dent(Obj, point, into, 20.0f)) g_dented++;
    OEDamage::ThrowDebris(Obj, point, Vector(-into.x, -into.y, 0.0f), 200.0f);
    Vector spin = OEPhysics::GetSpin(Obj);
    if (OEPhysics::ApplyImpulse(Obj, Vector(0.0f, 0.0f, 0.0f), Vector(0.0f, 0.0f, 0.0f))) g_pushed++;
}

void OnRest(GameObject *Obj, int Sub, int User)
{
    g_rest++;
}

int Standing()
{
    GameObject *A = Find("a");
    if (OEPhysics::HasBody(A) || OEPhysics::IsMoving(A)) return 1;
    Vector size = OEPhysics::GetSize(A);
    if (size.x < 179.0f || size.x > 181.0f || size.y < 82.0f || size.y > 84.0f || size.z <= 0.0f) return 2;
    if (!OEPhysics::SetBody(A) || !OEPhysics::HasBody(A) || OEPhysics::IsMoving(A)) return 3;
    if (!OEPhysics::SetBody(A, 200.0f, 90.0f, 70.0f, 1500.0f, 25.0f, 4.0f)) return 4;
    if (OEPhysics::GetSize(A).x < 199.0f) return 5;
    if (!OEPhysics::SetGrip(A, 640.0f, 1000.0f) || OEPhysics::SetGrip(A, -1.0f, 0.0f)) return 6;
    if (OEPhysics::ApplyImpulse(A, Vector(1000.0f, 0.0f, 0.0f), Vector(0.0f, 0.0f, 0.0f))) return 7;
    if (!OEPhysics::Release(A) || OEPhysics::HasBody(A) || OEPhysics::Release(A)) return 8;
    if (OEPhysics::Launch(A, -1.0f) || OEPhysics::Launch(A, 100000.0f)) return 9;
    if (OEPhysics::GetVelocity(A).x != 0.0f || OEPhysics::GetSpin(A).z != 0.0f) return 10;
    return 0;
}

int Damage()
{
    GameObject *C = Find("c");
    Vector point(0.0f, 2958.0f, 30.0f);
    if (OEDamage::GetDentCount(C) != 0 || OEDamage::Repair(C)) return 1;
    if (OEDamage::Dent(C, point, Vector(0.0f, 0.0f, -1.0f), 20.0f)) return 2;
    if (!OEDamage::Dent(C, point, Vector(0.0f, 1.0f, 0.0f), 20.0f)) return 3;
    if (OEDamage::Dent(C, point, Vector(0.0f, 1.0f, 0.0f), 20.0f) || OEDamage::GetDentCount(C) != 1) return 4;
    if (OEDamage::GetDoorPush(C) <= 0.0f || OEDamage::GetDoorShorten(C) < 0.0f) return 5;
    if (!OEDamage::ThrowDebris(C, point, Vector(0.0f, -1.0f, 0.0f), 300.0f)) return 6;
    if (OEDamage::ThrowDebris(C, point, Vector(0.0f, 0.0f, 0.0f), 300.0f)) return 7;
    if (!OEDamage::Repair(C) || OEDamage::GetDentCount(C) != 0 || OEDamage::GetDoorPush(C) != 0.0f) return 8;
    return 0;
}

int Trapped()
{
    GameObject *C = Find("c");
    GameObjectList lp("p");
    Person P(lp.GetObject(0));
    Person Before = OETrapped::Get(C);
    if (Before.IsValid() || OETrapped::Free(C)) return 1;
    if (!OETrapped::Put(C, &P) || OETrapped::Put(C, &P)) return 2;
    Person In = OETrapped::Get(C);
    if (!In.IsValid()) return 3;
    if (!OETrapped::Free(C)) return 4;
    Person After = OETrapped::Get(C);
    if (After.IsValid()) return 5;
    return 0;
}

int Queries()
{
    GameObject *C = Find("c");
    Vector from(-300.0f, 3000.0f, 0.0f);
    Vector to(300.0f, 3000.0f, 0.0f);
    if (OEQuery::IsClearRun(from, to, 100.0f)) return 1;
    if (!OEQuery::IsClearRun(from, to, 100.0f, C)) return 2;
    if (!OEQuery::IsClearRun(Vector(0.0f, -3000.0f, 0.0f), Vector(500.0f, -3000.0f, 0.0f), 100.0f)) return 3;
    if (OEQuery::IsClearRun(from, to, -1.0f, C)) return 4;
    if (OEQuery::JunctionCount(from, 5000.0f) != 0) return 5;
    Vector j = OEQuery::Junction(from, 5000.0f, 0);
    if (j.x != from.x || OEQuery::Junction(from, 5000.0f, -1).x != from.x) return 6;
    if (OEQuery::RoadArmCount(from) != 0 || OEQuery::RoadArm(from, 0) != 0.0f) return 7;
    if (OEEvent::GetPoint().x != 0.0f || OEEvent::GetDirection().x != 0.0f) return 8;
    return 0;
}

int Nulls()
{
    GameObject *None = NULL;
    Person *Nobody = NULL;
    Vector v(1.0f, 0.0f, 0.0f);
    if (OEPhysics::SetBody(None) || OEPhysics::Launch(None, 100.0f) || OEPhysics::SetGrip(None, 1.0f, 1.0f)) return 1;
    if (OEPhysics::Release(None) || OEPhysics::HasBody(None) || OEPhysics::IsMoving(None)) return 2;
    if (OEPhysics::GetSize(None).x != 0.0f || OEPhysics::ApplyImpulse(None, v, v)) return 3;
    if (OEPhysics::GetVelocity(None).x != 0.0f || OEPhysics::GetSpin(None).x != 0.0f) return 4;
    if (OEDamage::Dent(None, v, v, 10.0f) || OEDamage::GetDentCount(None) != 0 || OEDamage::Repair(None)) return 5;
    if (OEDamage::GetDoorPush(None) != 0.0f || OEDamage::GetDoorShorten(None) != 0.0f) return 6;
    if (OEDamage::ThrowDebris(None, v, v, 100.0f)) return 7;
    Person Got = OETrapped::Get(None);
    if (OETrapped::Put(None, Nobody) || OETrapped::Put(Find("c"), Nobody) || Got.IsValid()) return 8;
    if (OETrapped::Free(None) || OEPhysics::HasBody(Find("p"))) return 9;
    return 0;
}

int Launch()
{
    GameObject *A = Find("a");
    GameObject *B = Find("b");
    OEEvent::Subscribe("VehicleImpact", "OnImpact");
    OEEvent::Subscribe("VehicleAtRest", "OnRest");
    if (!OEPhysics::Launch(A, 800.0f) || !OEPhysics::Launch(B, 800.0f)) return 1;
    if (!OEPhysics::HasBody(A) || !OEPhysics::IsMoving(A)) return 2;
    if (OEPhysics::GetVelocity(A).x < 700.0f) return 3;
    if (OEPhysics::ApplyImpulse(A, Vector(1000.0f, 0.0f, 0.0f), Vector(0.0f, 0.0f, 0.0f))) return 4;
    if (OEPhysics::SetBody(A)) return 5;
    return 0;
}

int After()
{
    GameObject *A = Find("a");
    if (OEPhysics::HasBody(A) || OEPhysics::IsMoving(A)) return 1;
    if (g_impacts < 2 || g_dented < 1 || g_pushed < 1) return 2;
    if (g_rest != 2) return 3;
    if (OEDamage::GetDentCount(A) < 1 || !OEDamage::Repair(A)) return 4;
    return 0;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* prototype, const char* name, Vec3 at,
               float heading) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, prototype, name, at, heading, kNoPlayer});
    return id;
}

} // namespace

TEST_CASE("script: a script launches two cars, dents them on impact and frees a trapped person") {
    SimSetup setup;
    setup.vehicle_sizes["car.e4p"] = {180, 83};
    Simulation sim(setup);
    const ObjectId a = spawn(sim, ObjectKind::Vehicle, "car.e4p", "a", {-1000, 0, 0}, 0);
    const ObjectId b = spawn(sim, ObjectKind::Vehicle, "car.e4p", "b", {1000, 0, 0}, std::numbers::pi_v<float>);
    spawn(sim, ObjectKind::Vehicle, "car.e4p", "c", {0, 3000, 0}, 0);
    spawn(sim, ObjectKind::Person, "p.e4p", "p", {0, 3200, 0}, 0);

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto script = host.load_source("Scripts/OpenEmery/physics_api_test.script", kScript);
    REQUIRE(script);

    CHECK(call_int(host, *script, "Nulls") == 0);
    CHECK(call_int(host, *script, "Standing") == 0);
    CHECK(call_int(host, *script, "Damage") == 0);
    CHECK(call_int(host, *script, "Trapped") == 0);
    CHECK(call_int(host, *script, "Queries") == 0);
    CHECK(call_int(host, *script, "Launch") == 0);
    for (int i = 0; i < static_cast<int>(30.0f / sim.dt()) &&
                    (sim.has_vehicle_body(a) || sim.has_vehicle_body(b));
         ++i) {
        sim.tick();
    }
    sim.tick(); // hand out the last events
    CHECK(call_int(host, *script, "After") == 0);
    host.set_simulation(nullptr);
}
