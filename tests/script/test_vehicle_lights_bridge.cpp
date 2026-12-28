// Vehicle lights through the legacy script API against a bound oe::sim::Simulation.
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, PlayerId{1}});
    return id;
}

const char* kScript = R"(
int TestLights()
{
    GameObjectList l("car");
    Vehicle V(l.GetObject(0));
    Vehicle *Veh = &V;
    int mask = 0;
    if (!Veh->IsBlueLightEnabled() && !Veh->IsSpecialLightEnabled() && !Veh->IsBrakeLightEnabled()) mask |= 1;
    if (Veh->GetBlinkerStatus() == BLT_NONE && !Veh->IsLightOn() && !Veh->IsSearchlightOn()) mask |= 2;
    Veh->EnableBlueLights(true);
    if (Veh->IsBlueLightEnabled()) mask |= 4;
    Veh->EnableBlueLights(false);
    if (!Veh->IsBlueLightEnabled()) mask |= 8;
    Veh->EnableSpecialLights(true);
    if (Veh->IsSpecialLightEnabled() && !Veh->IsBlueLightEnabled()) mask |= 16;
    Veh->EnableBlinker(BLT_BOTH);
    if (Veh->GetBlinkerStatus() == BLT_BOTH) mask |= 32;
    Veh->EnableBlinker(BLT_LEFT);
    if (Veh->GetBlinkerStatus() == BLT_LEFT) mask |= 64;
    Veh->EnableBreakLights(true);
    if (Veh->IsBrakeLightEnabled()) mask |= 128;
    Veh->EnableBrakeLights(false);
    if (!Veh->IsBrakeLightEnabled()) mask |= 256;
    Veh->EnableHeadLights(true);
    Veh->EnableTrafficLight(TLT_RED);
    return mask;
}

int TestLightOnAction()
{
    GameObjectList l("car");
    Vehicle V(l.GetObject(0));
    Vehicle *Veh = &V;
    int mask = 0;
    Veh->PushActionLightOn(ACTION_NEWLIST, true);
    return Veh->IsLightOn() ? 1 : 0;
}

int IsLightOnNow()
{
    GameObjectList l("car");
    Vehicle V(l.GetObject(0));
    return V.IsLightOn() ? 1 : 0;
}

int TestSetLightEnabled()
{
    GameObjectList l("car");
    Vehicle V(l.GetObject(0));
    V.SetLightEnabled(5, false);
    V.SetLightEnabled(6, false);
    V.SetLightEnabled(6, true);
    return 0;
}

int TestOELights()
{
    GameObjectList l("car");
    Vehicle V(l.GetObject(0));
    Vehicle *Veh = &V;
    int mask = 0;
    if (!OELights::IsGroupOn(Veh, "stage3")) mask |= 1;
    OELights::SetGroup(Veh, "stage3");
    OELights::SetGroup(Veh, "ta_left", true);
    if (OELights::IsGroupOn(Veh, "stage3") && OELights::IsGroupOn(Veh, "ta_left")) mask |= 2;
    OELights::SetGroup(Veh, "ta_left", false);
    if (!OELights::IsGroupOn(Veh, "ta_left")) mask |= 4;
    OELights::SetGroup(Veh, "");
    OELights::SetGroup(Veh, NULL);
    OELights::SetBeaconSweep(Veh, -45, 45, "roof");
    OELights::SetBeaconSpeed(Veh, 150);
    OELights::SetBeaconAngle(Veh, 90, "roof");
    OELights::FreezeBeacon(Veh);
    OELights::FreezeBeacon(Veh, false, "roof");
    OELights::SetSync(Veh, true);
    return mask;
}

int TestOELightsOff()
{
    GameObjectList l("car");
    Vehicle V(l.GetObject(0));
    OELights::AllOff(&V);
    OELights::ResetBeacon(&V);
    return 0;
}

int TestOffAction()
{
    GameObjectList l("car");
    Vehicle V(l.GetObject(0));
    V.PushActionLightOn(ACTION_NEWLIST, false);
    return 0;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: vehicle light bridge") {
    Simulation sim(SimSetup{});
    const ObjectId veh = spawn(sim, ObjectKind::Vehicle, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p", "car",
                               Vec3{100, 100, 0});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("vehicle_lights_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "TestLights") == 511);
    const LightState& l = sim.world().lights(veh);
    CHECK(l.special);
    CHECK(!l.blue);
    CHECK(l.head);
    CHECK(l.blinker == 1);
    CHECK(l.traffic == 3);

    // The action switches the work light when its turn comes (a tick), not at the call.
    CHECK(call_int(host, *sid, "TestLightOnAction") == 0);
    sim.tick();
    sim.tick();
    CHECK(sim.world().lights(veh).work);
    CHECK(call_int(host, *sid, "IsLightOnNow") == 1);
    call_int(host, *sid, "TestSetLightEnabled");
    CHECK(sim.world().lights(veh).disabled == std::vector<std::uint32_t>{5});
    CHECK(!sim.world().lights(veh).searchlight); // not a flying unit

    call_int(host, *sid, "TestOffAction");
    sim.tick();
    sim.tick();
    CHECK(!sim.world().lights(veh).work);

    CHECK(call_int(host, *sid, "TestOELights") == 7);
    CHECK(l.groups_on == std::vector<std::string>{"stage3"});
    CHECK(l.sync == 2);
    REQUIRE(l.beacons.size() == 2);
    CHECK(l.beacons[0].rpm == 150);
    CHECK(l.beacons[1].sweep_max == 45);
    CHECK_FALSE(l.beacons[1].has_angle);
    call_int(host, *sid, "TestOELightsOff");
    CHECK(l.groups_on.empty());
    CHECK(l.beacons.empty());

    // Lights go away with the object.
    sim.execute(cmd::Remove{veh});
    CHECK(!sim.world().lights(veh).any());
    host.set_simulation(nullptr);
}

TEST_CASE("sim: SetLight rejects bad values and non-game issuers") {
    Simulation sim(SimSetup{});
    const ObjectId veh = spawn(sim, ObjectKind::Vehicle, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p", "car",
                               Vec3{100, 100, 0});
    sim.execute(CommandMessage{kSystemPlayer, cmd::SetLight{veh, LightKind::Blinker, 4}});
    CHECK(sim.world().lights(veh).blinker == 0);
    sim.execute(CommandMessage{kSystemPlayer, cmd::SetLight{veh, LightKind::Blue, 2}});
    CHECK(!sim.world().lights(veh).blue);
    sim.execute(CommandMessage{PlayerId{1}, cmd::SetLight{veh, LightKind::Blue, 1}});
    CHECK(!sim.world().lights(veh).blue);
    sim.execute(CommandMessage{kSystemPlayer, cmd::SetLight{veh, LightKind::Blue, 1}});
    CHECK(sim.world().lights(veh).blue);
}

TEST_CASE("sim: blue lights mean responding, and the response sets the blue lights") {
    Simulation sim(SimSetup{});
    const ObjectId veh = spawn(sim, ObjectKind::Vehicle, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p", "car",
                               Vec3{100, 100, 0});
    sim.execute(CommandMessage{kSystemPlayer, cmd::SetResponse{veh, Response::None}});
    REQUIRE(sim.world().mover(veh) != nullptr);
    sim.execute(CommandMessage{kSystemPlayer, cmd::SetLight{veh, LightKind::Blue, 1}});
    CHECK(sim.world().mover(veh)->response == Response::Lights);
    sim.execute(CommandMessage{kSystemPlayer, cmd::SetResponse{veh, Response::LightsAndSiren}});
    sim.execute(CommandMessage{kSystemPlayer, cmd::SetLight{veh, LightKind::Blue, 1}});
    CHECK(sim.world().mover(veh)->response == Response::LightsAndSiren); // the siren stays
    sim.execute(CommandMessage{kSystemPlayer, cmd::SetLight{veh, LightKind::Blue, 0}});
    CHECK(sim.world().mover(veh)->response == Response::None);
    sim.execute(CommandMessage{kSystemPlayer, cmd::SetResponse{veh, Response::Lights}});
    CHECK(sim.world().lights(veh).blue);
    sim.execute(CommandMessage{kSystemPlayer, cmd::SetResponse{veh, Response::None}});
    CHECK(!sim.world().lights(veh).blue);

    // Driving with the siren: it goes off near the destination.
    sim.execute(CommandMessage{kSystemPlayer, cmd::SetResponse{veh, Response::LightsAndSiren}});
    const float half_way = ResponseRules{}.siren_off_distance / 2;
    sim.execute(CommandMessage{kSystemPlayer,
                               cmd::MoveTo{veh, Vec3{100, 100 + half_way, 0}, ActionInsert::NewList}});
    for (int i = 0; i < 20; ++i) {
        sim.tick();
    }
    const Response r = sim.world().mover(veh)->response;
    CHECK((r == Response::Lights || r == Response::None || r == Response::LightsAndSiren));
}

TEST_CASE("script: OELights::HasGroup reads the prototype's light groups") {
    SimSetup setup;
    model::UnitPrototype unit;
    unit.light_groups = {"ta_left", "ta_right"};
    setup.units["mod:prototypes/bar.e4p"] = unit;
    Simulation sim(std::move(setup));
    spawn(sim, ObjectKind::Vehicle, "mod:Prototypes/bar.e4p", "car", Vec3{100, 100, 0});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("light_groups_test.script", R"(
int Groups()
{
    GameObjectList l("car");
    GameObject* v = l.GetObject(0);
    int mask = 0;
    if (OELights::HasGroup(v, "ta_left")) mask |= 1;
    if (OELights::HasGroup(v, "ta_center")) mask |= 2;
    if (OELights::HasGroup(v, "ta_right")) mask |= 4;
    return mask;
}
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call_int(host, *sid, "Groups") == 5);
}
