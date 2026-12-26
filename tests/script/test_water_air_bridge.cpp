// Water and air through the legacy script API against a bound oe::sim::Simulation.
#include "oe/model/map.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"
#include "../sim/sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
int dives = 0;
int Dives() { return dives; }
int arrivals = 0;
int Arrivals() { return arrivals; }
object AirMission : MissionScript
{
    void OnPostAction(const char *action, ActionCallback *data)
    {
        if (StrCompare(action, "EActionDive") == 0)
        {
            ActorList areas("search zone");
            if (areas.GetActor(0)->GetID() == data->Parameters[2].iValue) dives++;
        }
    }

    void OnHeliHasReachedFollowTarget(GameObject *heli, GameObject *target)
    {
        if (heli->HasName("heli") && target->HasName("diver")) arrivals++;
    }
};

int TestGame()
{
    int mask = 0;
    if (Game::ExistsDiveArea()) mask |= 1;
    if (Game::IsSubmergible(Vector(0, 0, 0))) mask |= 2;
    if (!Game::IsSubmergible(Vector(0, 1500, 0))) mask |= 4;
    if (Game::ExistsFreeLandingStage(true)) mask |= 8;
    if (!Game::ExistsFreeLandingStage(false)) mask |= 16;
    if (Game::ExistsFreeBridgeInstallPoint()) mask |= 32;
    if (!Game::ExistsEmptyFGRR_RL() && !Game::ExistsEmptyFGRR_TRL()) mask |= 64;
    Mission::SetCounter("Empty FGRR_RL", 1);
    if (!Game::ExistsEmptyFGRR_RL() || Game::ExistsEmptyFGRR_TRL()) return -1;
    Mission::SetCounter("Empty FGRR_TRL", 1);
    if (!Game::ExistsEmptyFGRR_TRL()) return -2;
    return mask;
}

int TestStages()
{
    GameObjectList lb("boat");
    Vehicle B(lb.GetObject(0));
    Vehicle *Boat = &B;
    int mask = 0;
    Vector pos(1000, 100, 0);
    int id = Boat->FindLandingStage(true, pos, 0.5);
    if (id == 77) mask |= 1;
    if (pos.y > 600 && pos.y < 800) mask |= 2; // rewritten towards the water side
    Vector far(-1500, -1500, 0);
    if (Boat->FindLandingStage(true, far, 0.5) < 0) mask |= 4;
    Vector p2(1000, 600, 0);
    if (!Boat->FindLandingStageFMB(p2, 0.7)) mask |= 8; // only a trailer stage exists
    if (Boat->IsInLandingStage(true, p2, 0.0) < 0) mask |= 16; // the boat stands far from it
    return mask;
}

int StartHoist()
{
    GameObjectList fleet("heli");
    GameObjectList people("patient");
    Vehicle heli(fleet.GetObject(0));
    if (heli.HasTransportOnStretcher() || !heli.IsOnGround()) return -1;
    if (heli.GetNumTransported() != 1) return -2;
    heli.PushActionLiftWithRope(ACTION_NEWLIST, people.GetObject(0));
    return 1;
}

int UnfastenPatient()
{
    GameObjectList fleet("heli");
    Vehicle heli(fleet.GetObject(0));
    if (!heli.HasTransportOnStretcher() || heli.GetNumTransported() != 1) return -1;
    heli.PushActionUnfastenPerson(ACTION_NEWLIST);
    return 1;
}

int TestHeli()
{
    GameObjectList lh("heli");
    Vehicle H(lh.GetObject(0));
    Vehicle *Heli = &H;
    int mask = 0;
    if (Heli->HasEngineerOnBoard()) mask |= 1;
    if (Heli->IsValidEngineerDropPosition(0, Vector(0, 1000, 0))) mask |= 2;
    if (Heli->GetValidLandingAngle(0, Vector(0, 1000, 0)) >= 0) mask |= 4;
    if (Heli->GetValidLandingAngle(0, Vector(0, 0, 0)) < 0) mask |= 8;
    if (Heli->IsValidLandingPosition(0, 0, 1000, 0) == 0.f) mask |= 16;
    if (Heli->IsValidLandingPosition(0, 0, 0, 0) < 0.f) mask |= 32;
    Heli->PushActionLetDownEngineer(ACTION_NEWLIST);
    return mask;
}

int TestEngineerGone()
{
    GameObjectList lh("heli");
    Vehicle H(lh.GetObject(0));
    Vehicle *Heli = &H;
    return Heli->HasEngineerOnBoard() ? 0 : 1;
}

int TestObjects()
{
    GameObjectList lp("diver");
    GameObject *P = lp.GetObject(0);
    GameObjectList lh("heli");
    Vehicle H(lh.GetObject(0));
    Vehicle *Heli = &H;
    int mask = 0;
    if (P->IsInsideWater()) mask |= 1;
    P->SetInsideWater(false);
    if (!P->IsInsideWater()) mask |= 2;
    P->SetFloatage(0.5);
    if (!P->IsBridge()) mask |= 4;
    if (!Heli->IsFGRBEmpty()) mask |= 8;
    if (!Heli->GetFollowTarget().IsValid()) mask |= 16;
    P->PushActionDive(ACTION_NEWLIST, 2);
    Heli->PushActionHeliFollow(ACTION_NEWLIST, P);
    return mask;
}

int StartJump()
{
    GameObjectList people("worker");
    Person p(people.GetObject(0));
    p.SetFleeing(true);
    p.PushActionJump(ACTION_NEWLIST, Vector(400, 0, -10));
    p.SetObjectPath(NULL);
    return p.IsCurrentAction("EActionJump") ? 1 : 0;
}

int RotorSound()
{
    GameObjectList lh("heli");
    Vehicle H(lh.GetObject(0));
    return H.GetHeliSound();
}

int TestFollowTarget()
{
    GameObjectList lh("heli");
    Vehicle H(lh.GetObject(0));
    Vehicle *Heli = &H;
    return Heli->GetFollowTarget().IsValid() ? 1 : 0;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: water and air bridge") {
    auto map = sim::test::flat_map();
    sim::test::set_area(map, 0, 120, 255, 135, 253);
    model::MapEntity stage;
    stage.kind = model::MapEntityKind::WaitingPoint;
    stage.id = 77;
    stage.name = "tfmb1";
    stage.waiting = model::MapWaitingPoint{{0, 1, 0}, {1000, 600, 0}, 300, 6};
    map.entities.push_back(stage);
    model::MapEntity br;
    br.kind = model::MapEntityKind::Trigger;
    br.id = 90;
    br.name = "bridge_install_1";
    br.points = {{-800, 0, 0}};
    map.entities.push_back(br);
    model::MapEntity zone;
    zone.kind = model::MapEntityKind::VirtualObject;
    zone.name = "lake";
    zone.reference = "Deep Water";
    zone.area = model::MapPolygon{{{-80, -80, 0}, {80, -80, 0}, {80, 80, 0}, {-80, 80, 0}}, {}, {}};
    map.entities.push_back(zone);
    zone.name = "search zone";
    zone.reference = "Diver";
    map.entities.push_back(zone);

    SimSetup setup;
    model::UnitPrototype person;
    person.person = model::PersonPrototype{};
    setup.units["p.e4p"] = person;
    model::UnitPrototype heli;
    heli.type = 102;
    heli.mover_class = model::MoverClass::Airplane;
    setup.units["heli.e4p"] = heli;
    setup.vehicle_sizes["heli.e4p"] = {600, 120};
    setup.vehicle_sizes["boat.e4p"] = {600, 120};
    Simulation sim(map, setup);
    auto spawn = [&](ObjectKind k, const char* proto, const char* name, Vec3 at) {
        const ObjectId id = sim.world().next_id();
        sim.execute(cmd::Spawn{k, proto, name, at, 0, PlayerId{1}});
        return id;
    };
    spawn(ObjectKind::Vehicle, "boat.e4p", "boat", {0, 1500, 0});
    const ObjectId h = spawn(ObjectKind::Vehicle, "heli.e4p", "heli", {0, 1000, 0});
    const ObjectId diver = spawn(ObjectKind::Person, "p.e4p", "diver", {0, 0, 0});
    const ObjectId engineer = spawn(ObjectKind::Person, "p.e4p", "operator", {0, 1000, 0});
    sim.execute(cmd::AssignCommand{engineer, "Repair"});
    sim.execute(cmd::AddPassenger{h, engineer});

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("water_air_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "TestGame") == 127);
    CHECK(call_int(host, *sid, "TestStages") == 31);
    const auto patient = spawn(ObjectKind::Person, "p.e4p", "patient", {0, 1000, 0});
    const auto rider = spawn(ObjectKind::Person, "p.e4p", "rider", {0, 1000, 0});
    sim.execute(cmd::SetMaxTransports{h, 1, true});
    sim.execute(cmd::AddTransport{h, rider});
    CHECK(call_int(host, *sid, "StartHoist") == 1);
    for (int i = 0; i < 80; ++i) sim.tick();
    REQUIRE(sim.world().mover(h)->stretcher_patient == patient);
    CHECK(call_int(host, *sid, "UnfastenPatient") == 1);
    for (int i = 0; i < 5; ++i) sim.tick();
    CHECK_FALSE(sim.world().mover(patient)->vehicle);
    CHECK(sim.world().mover(rider)->vehicle == h);
    // The hoist just released the patient inside the landing footprint.
    CHECK(sim.valid_landing_angle(h, {}, {0, 1000, 0}) < 0);
    sim.execute(cmd::SetPosition{patient, {1000, 1000, 0}});
    CHECK(call_int(host, *sid, "TestHeli") == 63);
    for (int i = 0; i < 100; ++i) {
        sim.tick();
    }
    CHECK(call_int(host, *sid, "TestEngineerGone") == 1);
    CHECK_FALSE(sim.world().mover(engineer)->vehicle);
    CHECK((sim.world().flags(sim.world().slot(engineer)) & (kHidden | kInVehicle)) == 0);
    sim.execute(cmd::SetMissionActive{true});
    CHECK(call_int(host, *sid, "TestObjects") == 31);
    CHECK(sim.world().water_air(diver).inside_water == 0);
    CHECK(sim.world().water_air(diver).floatage == doctest::Approx(0.5f));
    sim.tick();
    CHECK(call_int(host, *sid, "TestFollowTarget") == 1);
    CHECK(call_int(host, *sid, "Arrivals") == 0);
    for (int i = 0; i < 300; ++i) sim.tick();
    CHECK(call_int(host, *sid, "Arrivals") == 1);
    CHECK(sim.world().mover(h)->airborne);
    CHECK(call_int(host, *sid, "RotorSound") > 0); // a handle Audio::SetVolume takes
    CHECK(sim.follow_target(h) == diver);
    CHECK(call_int(host, *sid, "Dives") == 1);
    const ObjectId worker = spawn(ObjectKind::Person, "p.e4p", "worker", {400, 400, 0});
    CHECK(call_int(host, *sid, "StartJump") == 1);
    for (int i = 0; i < 10; ++i) sim.tick();
    const auto mid = sim.world().position(sim.world().slot(worker));
    CHECK(mid.z > 0);
    CHECK(mid.y > 0);
    CHECK(mid.y < 400);
    CHECK_FALSE(sim.persons().find(worker)->drowning());
    for (int i = 0; i < 15; ++i) sim.tick();
    CHECK(sim.persons().find(worker)->drowning());
    CHECK_FALSE(sim.persons().find(worker)->fleeing);
    CHECK(sim.mission_counter("Drowning") == 1);
    host.set_simulation(nullptr);
}

TEST_CASE("script: boat trailer resolves the map stage separately from actor IDs") {
    auto map = sim::test::flat_map();
    sim::test::set_area(map, 0, 120, 255, 135, 253);
    model::MapEntity stage;
    stage.kind = model::MapEntityKind::WaitingPoint;
    stage.id = 77;
    stage.waiting = model::MapWaitingPoint{{0, -1, 0}, {1000, 180, 35}, 250, 6};
    map.entities.push_back(stage);
    SimSetup setup;
    setup.units["trailer"].type = 13;
    setup.units["boat"].type = 12;
    setup.units["boat"].mover_class = model::MoverClass::Boat;
    Simulation sim(map, setup);
    const auto trailer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "trailer", "truck", {1000, 1400, 0}, 0, PlayerId{1}});
    const auto boat = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "boat", "rescue", {1000, 1400, 0}, 0, PlayerId{1}});
    sim.execute(cmd::PushOrder::initial_load(trailer, boat));

    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("launch.script", R"(
int Launch()
{
    GameObjectList fleet("truck");
    Vehicle truck(fleet.GetObject(0));
    Vector p(1000, 0, 0);
    int dock = truck.FindLandingStage(true, p, -0.7);
    if (!truck.HasBoatUploaded() || dock < 0) return 0;
    truck.PushActionMove(ACTION_NEWLIST, dock, TARGET_UNLOAD_TFMB);
    truck.PushActionUnload(ACTION_APPEND, dock);
    return dock;
}
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call_int(**host, *sid, "Launch") == 77);
    const auto& queue = sim.world().mover(trailer)->actions;
    REQUIRE(queue.size() == 2);
    CHECK(queue.front().target.y == doctest::Approx(355));
    CHECK(queue.back().target.y == doctest::Approx(5));
    (*host)->set_simulation(nullptr);
}
