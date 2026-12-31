// Object creation, removal and vehicle destruction through the legacy script API
// against a bound oe::sim::Simulation.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
int TestCreateAndUse()
{
    int mask = 0;

    GameObject obj = Game::CreateObject("mod:Prototypes/Objects/Misc/crate.e4p", "crate_1");
    if (obj.IsValid() && obj.GetID() > 0 && obj.GetObjectType() == TYPE_OBJECT &&
        obj.HasName("crate_1") &&
        StrCompare(obj.GetPrototypeFileName(), "mod:Prototypes/Objects/Misc/crate.e4p") == 0) {
        mask |= 1;
    }
    Vector unplaced = obj.GetPosition();
    if (unplaced.x != -65500.f || unplaced.y != 65500.f || unplaced.z != -65500.f) return -3;
    obj.SetPosition(Vector(100.0f, 200.0f, 5.0f));
    Vector op = obj.GetPosition();
    if (op.x > 99.0f && op.y > 199.0f) {
        mask |= 2;
    }

    Person per = Game::CreatePerson("mod:Prototypes/Persons/Fire Department/ff.e4p", "ff_1");
    if (per.IsValid() && per.GetID() > 0 && per.GetObjectType() == TYPE_PERSON &&
        per.HasName("ff_1")) {
        mask |= 4;
    }
    Vector before = per.GetPosition();
    if (before.x != -65500.f || before.y != 65500.f || before.z != -65500.f) return -1;
    per.SetPosition(Vector(300.0f, 400.0f, 0.0f));
    Vector after = per.GetPosition();
    if (after.x != 300.f || after.y != 400.f) return -2;
    per.PushActionMove(ACTION_NEWLIST, Vector(500.0f, 400.0f, 0.0f));
    if (!per.IsIdle()) {
        mask |= 8;
    }

    Vehicle veh = Game::CreateVehicle("mod:Prototypes/Vehicles/Fire Department/tlf.e4p", "tlf_1");
    if (veh.IsValid() && veh.GetID() > 0 && veh.GetObjectType() == TYPE_VEHICLE &&
        veh.HasName("tlf_1") && !veh.IsDestroyed()) {
        mask |= 16;
    }
    veh.SetPosition(Vector(600.0f, 700.0f, 0.0f));
    veh.PushActionMove(ACTION_NEWLIST, Vector(900.0f, 700.0f, 0.0f));
    if (!veh.IsIdle()) {
        mask |= 32;
    }

    // Lookup immediately after creation finds the spawned objects.
    GameObjectList found("TLF_1");
    VehicleList vehicles("TlF_1");
    PersonList people("FF_1");
    VehicleList wrongKind("ff_1");
    if (vehicles.GetNumVehicles() != 1 || vehicles.GetVehicle(0)->GetID() != veh.GetID() ||
        people.GetNumPersons() != 1 || people.GetPerson(0)->GetID() != per.GetID() ||
        wrongKind.GetNumVehicles() != 0) return -4;
    if (found.GetNumObjects() == 1 && found.GetObject(0)->GetID() == veh.GetID()) {
        mask |= 64;
    }

    // Vehicle::Destroy marks the vehicle destroyed without removing it.
    veh.Destroy();
    if (veh.IsValid() && veh.IsDestroyed()) {
        mask |= 128;
    }

    // Game::RemoveGameObject removes objects immediately.
    Game::RemoveGameObject(&obj);
    Game::RemoveGameObject(&per);
    Game::RemoveGameObject(&veh);
    if (!obj.IsValid() && !per.IsValid() && !veh.IsValid()) {
        mask |= 256;
    }

    // Edge cases: empty/null prototypes and null removals do not crash.
    GameObject bad1 = Game::CreateObject("", "bad");
    Person bad2 = Game::CreatePerson(0, "bad");
    Vehicle bad3 = Game::CreateVehicle("", 0);
    if (!bad1.IsValid() && !bad2.IsValid() && !bad3.IsValid()) {
        mask |= 512;
    }
    Game::RemoveGameObject(0);
    Game::RemoveGameObject(&obj);

    // Null name creates a valid object with an empty name.
    GameObject unnamed = Game::CreateObject("mod:Prototypes/Objects/Misc/cone.e4p", 0);
    if (unnamed.IsValid() && StrCompare(unnamed.GetName(), "") == 0) {
        mask |= 1024;
    }
    Game::RemoveGameObject(&unnamed);

    return mask;
}
)";

} // namespace

TEST_CASE("script: CreateObject, CreatePerson, CreateVehicle, RemoveGameObject, Destroy") {
    Simulation sim(SimSetup{});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);

    const auto sid_res = host.load_source("Scripts/Game/Command/create_objects_test.script", kScript);
    REQUIRE(sid_res);

    const auto res = host.call_function(*sid_res, "TestCreateAndUse", {});
    REQUIRE(res);
    REQUIRE(std::holds_alternative<std::int64_t>(*res));
    CHECK(std::get<std::int64_t>(*res) == ((1 << 11) - 1));
    CHECK(sim.world().size() == 0);
}

namespace {

// The text of tests/script/scripts/<name>.script (empty if it cannot be read).
std::string read_test_script(const char* name)
{
    std::string source;
    const std::string path = std::string(OE_TEST_SCRIPT_DIR) + "/" + name + ".script";
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[4096];
        std::size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) source.append(buf, n);
        std::fclose(f);
    }
    return source;
}

// Runs `Run(arg)` of a loop-scope test script `rounds` times per argument and checks the result.
struct LoopScopeRunner {
    Simulation sim{SimSetup{}};
    vfs::Vfs empty_vfs;
    std::vector<std::string> log;
    std::unique_ptr<LegacyScriptHost> host;
    ScriptId script{};
    std::size_t startup = 0; // messages from creating the host, before the script

    explicit LoopScopeRunner(const char* name)
    {
        LegacyScriptHost::Options options;
        options.on_message = [this](const ScriptMessage& m) { log.push_back(m.text); };
        auto host_res = LegacyScriptHost::create(empty_vfs, options);
        REQUIRE(host_res);
        host = std::move(*host_res);
        host->set_simulation(&sim);
        startup = log.size();
        const std::string source = read_test_script(name);
        REQUIRE_FALSE(source.empty());
        const auto sid = host->load_source(std::string("Scripts/Game/Command/") + name + ".script", source);
        REQUIRE(sid);
        script = *sid;
    }

    std::int64_t run(int arg)
    {
        const Value args[] = {std::int64_t{arg}};
        const auto r = host->call_function(script, "Run", args);
        REQUIRE(r);
        REQUIRE(std::holds_alternative<std::int64_t>(*r));
        return std::get<std::int64_t>(*r);
    }
};

} // namespace

// A member function keeps its class scope after a loop that makes objects (KH's FOXCMHelper::SpawnCall,
// third_party/cint/README.md change 23). `Person p = Game::CreatePerson(..)` inside a loop was compiled
// into the loop's bytecode; that crashed in malloc on a later call, and after the loop `this` was null
// and the class's member functions "not defined in current scope".
TEST_CASE("script: a member function still finds its class after a loop that creates persons") {
    LoopScopeRunner t("loop_scope");
    // Show(10) + this->Show(1, 1): 10 + 2 = 12; the branch adds 1, 100 or nothing.
    for (int round = 0; round < 3; ++round) {
        CHECK(t.run(1) == 13);
        CHECK(t.run(515) == 112);
        CHECK(t.run(516) == 12);
        CHECK(t.run(99) == 12);
    }
    for (std::size_t i = t.startup; i < t.log.size(); ++i) MESSAGE(t.log[i]);
    CHECK(t.log.size() == t.startup);
}

// KH's shape (FOXCallManager::ShowEvent after the spawn loop): the member function that spawns persons
// into a local keeps `this`, its other member functions and its data members after the loop; a loop of
// no passes and a loop of many passes both do.
TEST_CASE("script: a member function that spawns persons in a loop keeps this and its members") {
    LoopScopeRunner t("loop_scope_member");
    for (int round = 0; round < 3; ++round) {
        // (Count() twice = 2 * n) * 1000 + ShowEvent(5, 0) + this->ShowEvent(10, 1) = 16.
        CHECK(t.run(3) == 6016);
        CHECK(t.run(0) == 16);
        CHECK(t.run(12) == 24016);
        CHECK(t.run(1) == 2016);
    }
    for (std::size_t i = t.startup; i < t.log.size(); ++i) MESSAGE(t.log[i]);
    CHECK(t.log.size() == t.startup);
}

// A loop whose body declares an object of a script class: every pass runs, and the member function's
// scope is intact afterwards.
TEST_CASE("script: a loop that declares a class object keeps the member function's scope") {
    LoopScopeRunner t("loop_scope_object");
    for (int round = 0; round < 3; ++round) {
        CHECK(t.run(4) == 2 * (4 + 100));
        CHECK(t.run(0) == 2 * 100);
        CHECK(t.run(9) == 2 * (9 + 100));
    }
    for (std::size_t i = t.startup; i < t.log.size(); ++i) MESSAGE(t.log[i]);
    CHECK(t.log.size() == t.startup);
}
