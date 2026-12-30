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

const char* kHiddenScript = R"(
int Run()
{
    GameObjectList l = Game::GetGameObjects("caller");
    GameObject *caller = l.GetObject(0);
    GameObjectList n = Game::GetGameObjects("veh_near");
    n.GetObject(0)->Hide();
    if (caller->GetObjectsInRange(2500.0f).GetNumObjects() != 0) return -1;
    n.GetObject(0)->Show();
    if (caller->GetObjectsInRange(2500.0f).GetNumObjects() != 1) return -2;
    if (Game::IsInGroup(caller, 2)) return -3;
    Game::AddToGroup(caller, 2);
    if (!Game::IsInGroup(caller, 2)) return -4;
    System::SetEnv("e4_rf_pos", "40");
    if (StrCompare(System::GetEnvString("e4_rf_pos"), "40") != 0) return -5;
    return 1;
}
)";

const char* kHiddenPersonScript = R"(
int Run()
{
    GameObjectList l = Game::GetGameObjects("caller");
    GameObject *caller = l.GetObject(0);
    Game::GetGameObjects("holder").GetObject(0)->Hide();
    Game::GetGameObjects("veh_near").GetObject(0)->Hide();
    Game::GetGameObjects("crate").GetObject(0)->Hide();
    GameObjectList list = caller->GetObjectsInRange(2500.0f);
    if (list.GetNumObjects() != 1) return -1;
    if (!list.GetObject(0)->HasName("holder")) return -2;
    return 1;
}
)";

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

TEST_CASE("script: hidden objects are not in range; groups and engine variables read back") {
    Simulation sim(SimSetup{});
    spawn(sim, ObjectKind::Person, "caller", {0, 0, 0});
    spawn(sim, ObjectKind::Vehicle, "veh_near", {500, 0, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("Scripts/Game/Command/hidden_range_test.script", kHiddenScript);
    REQUIRE(sid);
    CHECK(call_int(host, *sid, "Run") == 1);
    host.set_simulation(nullptr);
}

TEST_CASE("script: hidden persons stay in range, hidden vehicles and things do not") {
    Simulation sim(SimSetup{});
    spawn(sim, ObjectKind::Person, "caller", {0, 0, 0});
    spawn(sim, ObjectKind::Person, "holder", {200, 0, 0});
    spawn(sim, ObjectKind::Vehicle, "veh_near", {500, 0, 0});
    spawn(sim, ObjectKind::Object, "crate", {300, 0, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("Scripts/Game/Command/hidden_person_range_test.script", kHiddenPersonScript);
    REQUIRE(sid);
    CHECK(call_int(host, *sid, "Run") == 1);
    host.set_simulation(nullptr);
}
