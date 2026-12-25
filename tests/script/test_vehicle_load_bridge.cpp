// Prototype/model swapping and vehicle passenger/transport/enclosed-person load
// through the legacy script API against a bound oe::sim::Simulation.
#include "oe/script/legacy_dispatch.hpp"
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

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at,
               PlayerId owner = PlayerId{1}) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, owner});
    return id;
}

const char* kScript = R"(
int TestProtoAndModel()
{
    GameObjectList l("car");
    GameObject *Obj = l.GetObject(0);
    int mask = 0;
    Obj->ChangePrototype("mod:Prototypes/Vehicles/Fire Department/rw.e4p");
    if (StrCompare(Obj->GetPrototypeName(), "rw") == 0) mask |= 1;
    if (StrCompare(Obj->GetPrototypeFileName(), "mod:Prototypes/Vehicles/Fire Department/rw.e4p") == 0) mask |= 2;

    Obj->ChangeModel("mod:Models/Vehicles/rw_open.v3o");
    // ChangeModel keeps the prototype intact.
    if (StrCompare(Obj->GetPrototypeName(), "rw") == 0) mask |= 4;

    Obj->ChangePrototype("mod:Prototypes/Vehicles/Police/stw.e4p");
    if (StrCompare(Obj->GetPrototypeName(), "stw") == 0) mask |= 8;
    return mask;
}

int TestPassengersAndTransports()
{
    GameObjectList lv("car"); GameObjectList l1("p1"); GameObjectList l2("p2"); GameObjectList l3("victim");
    Vehicle V(lv.GetObject(0)); Person A(l1.GetObject(0)); Person B(l2.GetObject(0)); Person C(l3.GetObject(0));
    Vehicle *Veh = &V; Person *P1 = &A; Person *P2 = &B; Person *P3 = &C;
    int mask = 0;
    Veh->SetMaxPassengers(2);
    if (Veh->GetFreePassengers() == 2) mask |= 1;
    if (Veh->AddPassenger(*P1)) mask |= 2;
    Actor *target = lv.GetObject(0);
    Actor *nonvehicle = l1.GetObject(0);
    if (nonvehicle->AddPassenger(&B)) return -1;
    if (target->AddPassenger(&B)) mask |= 4;
    if (!Veh->AddPassenger(*P3)) mask |= 8;
    if (Veh->GetNumPassengers() == 2 && Veh->GetFreePassengers() == 0) mask |= 16;

    // Without force, max_passengers does not drop below current count.
    Veh->SetMaxPassengers(0, false);
    if (Veh->GetNumPassengers() == 2 && Veh->GetFreePassengers() == 0) mask |= 32;

    if (Veh->RemovePassenger(*P1)) mask |= 64;
    if (!Veh->RemovePassenger(*P1)) mask |= 128; // already removed
    if (Veh->GetNumPassengers() == 1 && Veh->GetFreePassengers() == 1) mask |= 256;

    // Transports: P1 and P3 are free.
    Veh->SetMaxTransports(1);
    if (Veh->AddTransport(*P1)) mask |= 512;
    if (!Veh->AddTransport(*P3)) mask |= 1024;
    if (Veh->GetNumTransported() == 1 && Veh->GetFreeTransports() == 0) mask |= 2048;

    if (Veh->RemoveTransport(*P1)) mask |= 4096;
    if (Veh->GetNumTransported() == 0 && Veh->GetFreeTransports() == 1) mask |= 8192;

    // Force sets max_passengers even below current count.
    Veh->SetMaxPassengers(0, true);
    if (Veh->GetFreePassengers() == 0) mask |= 16384;
    return mask;
}

int TestEnclosedPerson()
{
    GameObjectList lv("car");
    Vehicle V(lv.GetObject(0));
    Vehicle *Veh = &V;
    int mask = 0;
    if (!Veh->HasEnclosedPerson() && !Game::ExistsCarWithEnclosedPerson()) mask |= 1;
    if (!Veh->SetEnclosedPerson("no_such_person")) mask |= 2;
    if (Veh->SetEnclosedPerson("victim")) mask |= 4;
    if (Veh->HasEnclosedPerson() && Game::ExistsCarWithEnclosedPerson()) mask |= 8;
    PersonList victims("victim");
    victims.GetPerson(0)->Injure(INJUREREASON_ENERGY);
    if (Game::GetNumInjuredPersonNotOnTransport() != 1) return -1;
    Veh->Hide();
    if (Game::ExistsCarWithEnclosedPerson() || Game::GetNumInjuredPersonNotOnTransport() != 0) return -2;
    Veh->Show();
    if (Veh->RemoveEnclosedPerson()) mask |= 16;
    if (!Veh->HasEnclosedPerson() && !Game::ExistsCarWithEnclosedPerson()) mask |= 32;
    if (!Veh->RemoveEnclosedPerson()) mask |= 64;
    return mask;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: vehicle load and prototype/model swap bridge") {
    Simulation sim(SimSetup{});
    const ObjectId veh = spawn(sim, ObjectKind::Vehicle, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p",
                               "car", Vec3{100, 100, 0});
    const ObjectId p1 = spawn(sim, ObjectKind::Person, "p1.e4p", "p1", Vec3{105, 100, 0});
    spawn(sim, ObjectKind::Person, "p2.e4p", "p2", Vec3{110, 100, 0});
    spawn(sim, ObjectKind::Person, "p3.e4p", "victim", Vec3{115, 100, 0});

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("vehicle_load_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    const std::uint32_t slot = sim.world().slot(veh);
    REQUIRE(slot != World::kNoSlot);
    CHECK(call_int(host, *sid, "TestProtoAndModel") == 15);
    CHECK(sim.world().prototype(slot) == "mod:Prototypes/Vehicles/Police/stw.e4p");
    CHECK(sim.world().model(slot).empty());

    CHECK(call_int(host, *sid, "TestPassengersAndTransports") == 32767);
    const Mover* pm1 = sim.world().mover(p1);
    REQUIRE(pm1 != nullptr);
    CHECK(!pm1->vehicle);
    CHECK((sim.world().flags(pm1->slot) & (kHidden | kInVehicle)) == 0);

    CHECK(call_int(host, *sid, "TestEnclosedPerson") == 127);
    host.set_simulation(nullptr);
}
