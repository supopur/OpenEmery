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
int TestProtoAndModel(GameObject *Obj)
{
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

int TestPassengersAndTransports(Vehicle *Veh, Person *P1, Person *P2, Person *P3)
{
    int mask = 0;
    Veh->SetMaxPassengers(2);
    if (Veh->GetFreePassengers() == 2) mask |= 1;
    if (Veh->AddPassenger(*P1)) mask |= 2;
    if (Veh->AddPassenger(*P2)) mask |= 4;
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

int TestEnclosedPerson(Vehicle *Veh)
{
    int mask = 0;
    if (!Veh->HasEnclosedPerson() && !Game::ExistsCarWithEnclosedPerson()) mask |= 1;
    if (!Veh->SetEnclosedPerson("no_such_person")) mask |= 2;
    if (Veh->SetEnclosedPerson("victim")) mask |= 4;
    if (Veh->HasEnclosedPerson() && Game::ExistsCarWithEnclosedPerson()) mask |= 8;
    if (Veh->RemoveEnclosedPerson()) mask |= 16;
    if (!Veh->HasEnclosedPerson() && !Game::ExistsCarWithEnclosedPerson()) mask |= 32;
    if (!Veh->RemoveEnclosedPerson()) mask |= 64;
    return mask;
}
)";

} // namespace

TEST_CASE("vehicle load and prototype/model swap bridge") {
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host.has_value());
    REQUIRE((*host)->load_source("vehicle_load_test.script", kScript));

    Simulation sim(SimSetup{});
    (*host)->set_simulation(&sim);

    const ObjectId veh = spawn(sim, ObjectKind::Vehicle, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p",
                               "car", Vec3{100, 100, 0});
    const ObjectId p1 = spawn(sim, ObjectKind::Person, "p1.e4p", "p1", Vec3{105, 100, 0});
    const ObjectId p2 = spawn(sim, ObjectKind::Person, "p2.e4p", "p2", Vec3{110, 100, 0});
    const ObjectId p3 = spawn(sim, ObjectKind::Person, "p3.e4p", "victim", Vec3{115, 100, 0});

    SUBCASE("ChangePrototype and ChangeModel") {
        const std::uint32_t slot = sim.world().slot(veh);
        REQUIRE(slot != World::kNoSlot);
        CHECK((*host)->eval_int("TestProtoAndModel((GameObject*)" + std::to_string(veh.value) + ");") == 15);
        CHECK(sim.world().prototype(slot) == "mod:Prototypes/Vehicles/Police/stw.e4p");
        CHECK(sim.world().model(slot).empty());

        // Calling ChangeModel directly updates World::model(slot).
        (*host)->eval_void("((GameObject*)" + std::to_string(veh.value) +
                           ")->ChangeModel(\"mod:Models/Vehicles/stw_damaged.v3o\");");
        CHECK(sim.world().model(slot) == "mod:Models/Vehicles/stw_damaged.v3o");
        CHECK(sim.world().prototype(slot) == "mod:Prototypes/Vehicles/Police/stw.e4p");
    }

    SUBCASE("passengers and transports") {
        const std::string expr = "TestPassengersAndTransports((Vehicle*)" + std::to_string(veh.value) +
                                 ", (Person*)" + std::to_string(p1.value) + ", (Person*)" +
                                 std::to_string(p2.value) + ", (Person*)" + std::to_string(p3.value) + ");";
        CHECK((*host)->eval_int(expr) == 32767);
        const Mover* pm1 = sim.world().mover(p1);
        REQUIRE(pm1 != nullptr);
        CHECK(!pm1->vehicle);
        CHECK((sim.world().flags(pm1->slot) & (kHidden | kInVehicle)) == 0);
        const Mover* vm = sim.world().mover(veh);
        REQUIRE(vm != nullptr);
        CHECK(vm->max_passengers == 0);
    }

    SUBCASE("enclosed person") {
        CHECK((*host)->eval_int("TestEnclosedPerson((Vehicle*)" + std::to_string(veh.value) + ");") == 127);
    }
}
