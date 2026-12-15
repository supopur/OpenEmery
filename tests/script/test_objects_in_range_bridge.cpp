// GameObject::GetObjectsInRange through the legacy script API against a bound oe::sim::Simulation.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, "", name, at, 0, PlayerId{1}});
    return id;
}

const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int CheckAllInRange()
{
    GameObject *caller = Find("caller");
    if (!caller->IsValid()) return -1;
    GameObjectList list = caller->GetObjectsInRange(2500.0f);
    if (list.GetNumObjects() != 3) return -2;
    if (!list.GetObject(0)->HasName("crate")) return -3;
    if (!list.GetObject(1)->HasName("veh_near")) return -4;
    if (!list.GetObject(2)->HasName("veh_far")) return -5;
    return 1;
}

int CheckVehiclesOnly()
{
    GameObject *caller = Find("caller");
    GameObjectList list = caller->GetObjectsInRange(2500.0f, ACTOR_VEHICLE);
    if (list.GetNumObjects() != 2) return -1;
    if (!list.GetObject(0)->HasName("veh_near")) return -2;
    if (!list.GetObject(1)->HasName("veh_far")) return -3;
    return 1;
}

int CheckCallerExcluded()
{
    GameObject *caller = Find("caller");
    GameObjectList list = caller->GetObjectsInRange(2500.0f, ACTOR_PERSON);
    return list.GetNumObjects();
}

int CheckInvalidCaller()
{
    GameObject invalid;
    GameObjectList list = invalid.GetObjectsInRange(2500.0f);
    return list.GetNumObjects();
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: GameObject::GetObjectsInRange filters by distance, type and excludes caller") {
    Simulation sim(SimSetup{});
    spawn(sim, ObjectKind::Person, "caller", {0, 0, 0});
    spawn(sim, ObjectKind::Vehicle, "veh_far", {1500, 0, 0});
    spawn(sim, ObjectKind::Vehicle, "veh_near", {500, 0, 0});
    spawn(sim, ObjectKind::Vehicle, "veh_out", {3000, 0, 0});
    spawn(sim, ObjectKind::Object, "crate", {300, 0, 5000});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/Command/objects_in_range_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    CHECK(call_int(host, sid, "CheckAllInRange") == 1);
    CHECK(call_int(host, sid, "CheckVehiclesOnly") == 1);
    CHECK(call_int(host, sid, "CheckCallerExcluded") == 0);
    CHECK(call_int(host, sid, "CheckInvalidCaller") == 0);

    host.set_simulation(nullptr);
}
