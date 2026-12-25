// Actor::SetUserData and Actor::GetUserData through the legacy script API against a bound oe::sim::Simulation.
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

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, "", name, at, 0, PlayerId{1}});
    return id;
}

const char* kScript = R"(
int ReadUserData(GameObject *Obj)
{
    return Obj->GetUserData();
}

void WriteUserData(GameObject *Obj, int value)
{
    Obj->SetUserData(value);
}

int StoreVehicleId(GameObject *PersonObj, GameObject *Veh)
{
    PersonObj->SetUserData(Veh->GetID());
    return PersonObj->GetUserData();
}
)";

std::int64_t call_read(LegacyScriptHost& host, ScriptId sid, ObjectId obj) {
    const std::vector<Value> args{game_object_ref(obj)};
    auto r = host.call_function(sid, "ReadUserData", args);
    REQUIRE(r);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

void call_write(LegacyScriptHost& host, ScriptId sid, ObjectId obj, int value) {
    const std::vector<Value> args{game_object_ref(obj), std::int64_t{value}};
    auto r = host.call_function(sid, "WriteUserData", args);
    REQUIRE(r);
}

} // namespace

TEST_CASE("script: Actor::SetUserData and GetUserData store a free integer per object") {
    Simulation sim(SimSetup{});
    const ObjectId veh = spawn(sim, ObjectKind::Vehicle, "engine", {0, 0, 0});
    const ObjectId person = spawn(sim, ObjectKind::Person, "ff", {100, 0, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/Command/user_data_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    // Default is 0 on both person and vehicle.
    CHECK(call_read(host, sid, person) == 0);
    CHECK(call_read(host, sid, veh) == 0);
    CHECK(sim.world().user_data(sim.world().slot(person)) == 0);
    CHECK(sim.world().user_data(sim.world().slot(veh)) == 0);

    // Set on person (e.g. remembering vehicle id) and on vehicle.
    const std::vector<Value> args{game_object_ref(person), game_object_ref(veh)};
    auto r = host.call_function(sid, "StoreVehicleId", args);
    REQUIRE(r);
    CHECK(std::get<std::int64_t>(*r) == static_cast<std::int64_t>(veh.value));
    CHECK(call_read(host, sid, person) == static_cast<std::int64_t>(veh.value));
    CHECK(sim.world().user_data(sim.world().slot(person)) == static_cast<int>(veh.value));

    call_write(host, sid, veh, -42);
    CHECK(call_read(host, sid, veh) == -42);
    CHECK(sim.world().user_data(sim.world().slot(veh)) == -42);

    // Removing the vehicle keeps the person's user data intact across swap-remove,
    // and accessing the removed vehicle returns 0 / does nothing.
    sim.execute(cmd::Remove{veh});
    CHECK(call_read(host, sid, veh) == 0);
    call_write(host, sid, veh, 99);
    CHECK(call_read(host, sid, veh) == 0);
    CHECK(call_read(host, sid, person) == static_cast<std::int64_t>(veh.value));

    // Direct sim command on nonexistent object changes nothing.
    sim.execute(cmd::SetUserData{ObjectId{99999}, 123});
    CHECK(call_read(host, sid, person) == static_cast<std::int64_t>(veh.value));

    host.set_simulation(nullptr);
}

TEST_CASE("script: Actor::SetUserData and GetUserData work on spawn, path and trigger actors") {
    model::Map map;
    model::MapEntity sp;
    sp.kind = model::MapEntityKind::SpawnPoint;
    sp.name = "sp_1";
    map.entities.push_back(std::move(sp));
    model::MapEntity path;
    path.kind = model::MapEntityKind::Path;
    path.name = "path_1";
    path.points = {{0, 0, 0}, {100, 0, 0}};
    map.entities.push_back(std::move(path));
    model::MapEntity trig;
    trig.kind = model::MapEntityKind::Trigger;
    trig.name = "trig_1";
    trig.area.emplace();
    trig.area->points = {{0, 0, 0}, {100, 0, 0}, {100, 100, 0}, {0, 100, 0}};
    map.entities.push_back(std::move(trig));

    Simulation sim(map, SimSetup{});
    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("Scripts/Game/Command/actor_user_data.script", R"(
int Check()
{
    Actor sp = Game::GetActors("sp_1").GetActor(0);
    Actor path = Game::GetActors("path_1").GetActor(0);
    Actor trig = Game::GetActors("trig_1").GetActor(0);
    if (!sp.IsValid() || !path.IsValid() || !trig.IsValid()) return -1;
    if (sp.GetUserData() != 0 || path.GetUserData() != 0 || trig.GetUserData() != 0) return -2;
    sp.SetUserData(11);
    path.SetUserData(22);
    trig.SetUserData(33);
    if (sp.GetUserData() != 11 || path.GetUserData() != 22 || trig.GetUserData() != 33) return -3;
    path.SetUserData(0);
    if (path.GetUserData() != 0 || sp.GetUserData() != 11 || trig.GetUserData() != 33) return -4;
    return 1;
}
)");
    REQUIRE(sid);
    auto r = host.call_function(*sid, "Check");
    REQUIRE(r);
    CHECK(std::get<std::int64_t>(*r) == 1);
    host.set_simulation(nullptr);
}
