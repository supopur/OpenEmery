// VehicleList queries through the legacy script API against a bound oe::sim::Simulation:
// default-constructed empty list, case-insensitive name lookup (ignoring non-vehicles),
// inclusive VehicleType range lookup, and out-of-range GetVehicle handling.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

SimSetup setup() {
    SimSetup s;
    model::UnitPrototype rw;
    rw.type = 7; // VT_FIREFIGHTERS_RW
    s.units["rw.e4p"] = rw;
    s.vehicle_sizes["rw.e4p"] = {600, 120};

    model::UnitPrototype tlf;
    tlf.type = 8; // VT_FIREFIGHTERS_TLF
    s.units["tlf.e4p"] = tlf;
    s.vehicle_sizes["tlf.e4p"] = {600, 120};

    model::UnitPrototype rtw;
    rtw.type = 24; // VT_AMBULANCE_RTW
    s.units["rtw.e4p"] = rtw;
    s.vehicle_sizes["rtw.e4p"] = {600, 120};
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, PlayerId{1}});
    return id;
}

const char* kScript = R"(
int TestEmpty()
{
    VehicleList empty;
    if (empty.GetNumVehicles() != 0)
        return -1;
    Vehicle *v = empty.GetVehicle(0);
    if (!v || v->IsValid())
        return -2;
    return 1;
}

int TestByName()
{
    VehicleList l("engine1");
    if (l.GetNumVehicles() != 2)
        return -1;
    Vehicle *v0 = l.GetVehicle(0);
    Vehicle *v1 = l.GetVehicle(1);
    if (!v0->IsValid() || !v1->IsValid())
        return -2;
    if (v0->GetType() != ACTOR_VEHICLE || v1->GetType() != ACTOR_VEHICLE)
        return -3;
    if (v0->GetID() == v1->GetID())
        return -4;

    VehicleList missing("no_such_vehicle");
    if (missing.GetNumVehicles() != 0)
        return -5;
    return 1;
}

int TestByTypeRange()
{
    VehicleList ff(VT_FIREFIGHTERS_RW, VT_FIREFIGHTERS_TLF);
    if (ff.GetNumVehicles() != 2)
        return -1;

    VehicleList single(VT_AMBULANCE_RTW, VT_AMBULANCE_RTW);
    if (single.GetNumVehicles() != 1)
        return -2;
    if (single.GetVehicle(0)->GetVehicleType() != VT_AMBULANCE_RTW)
        return -3;

    VehicleList inverted(VT_AMBULANCE_RTW, VT_FIREFIGHTERS_RW);
    if (inverted.GetNumVehicles() != 0)
        return -4;
    return 1;
}

int TestInvalidIndex()
{
    VehicleList l("Engine1");
    if (l.GetNumVehicles() != 2)
        return -1;
    Vehicle *neg = l.GetVehicle(-1);
    Vehicle *oob = l.GetVehicle(2);
    if (!neg || neg->IsValid())
        return -2;
    if (!oob || oob->IsValid())
        return -3;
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

TEST_CASE("script: VehicleList filters vehicles by name and type range") {
    Simulation sim(setup());
    spawn(sim, ObjectKind::Vehicle, "rw.e4p", "Engine1", {0, 0, 0});
    spawn(sim, ObjectKind::Vehicle, "tlf.e4p", "Engine1", {800, 0, 0});
    spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "Medic1", {1600, 0, 0});
    spawn(sim, ObjectKind::Person, "", "Engine1", {200, 200, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/Command/vehicle_list_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    CHECK(call_int(host, sid, "TestEmpty") == 1);
    CHECK(call_int(host, sid, "TestByName") == 1);
    CHECK(call_int(host, sid, "TestByTypeRange") == 1);
    CHECK(call_int(host, sid, "TestInvalidIndex") == 1);

    host.set_simulation(nullptr);
}
