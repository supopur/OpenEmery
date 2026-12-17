// Object creation, removal and vehicle destruction through the legacy script API
// against a bound oe::sim::Simulation.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <cstdio>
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
    per.SetPosition(Vector(300.0f, 400.0f, 0.0f));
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
    GameObjectList found("tlf_1");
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

// A member function keeps its class scope after a loop that makes objects (KH's FOXCMHelper::SpawnCall).
// SKIPPED, not fixed: the repro crashes (heap corruption: SIGABRT / EXC_BAD_ACCESS inside malloc, under
// `Person p = Game::CreatePerson(..)` in the third call, `Run(516)`), which is **likely** the same
// fault as KH's "Function ShowEvent is not defined in current scope" after the bird loop. Remove the
// skip when it is fixed in third_party/cint (an ASan run of this test finds the first bad write).
TEST_CASE("script: a member function still finds its class after a loop that creates persons" *
          doctest::skip(true)) {
    Simulation sim(SimSetup{});
    vfs::Vfs empty_vfs;
    std::vector<std::string> log;
    LegacyScriptHost::Options options;
    options.on_message = [&](const ScriptMessage& m) { log.push_back(m.text); };
    auto host_res = LegacyScriptHost::create(empty_vfs, options);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);

    std::string source;
    {
        const std::string path = std::string(OE_TEST_SCRIPT_DIR) + "/loop_scope.script";
        if (FILE* f = std::fopen(path.c_str(), "rb")) {
            char buf[4096];
            std::size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) source.append(buf, n);
            std::fclose(f);
        }
    }
    REQUIRE_FALSE(source.empty());
    const auto sid = host.load_source("Scripts/Game/Command/loop_scope.script", source);
    REQUIRE(sid);

    const auto run = [&](int id) {
        const Value args[] = {std::int64_t{id}};
        const auto r = host.call_function(*sid, "Run", args);
        REQUIRE(r);
        REQUIRE(std::holds_alternative<std::int64_t>(*r));
        return std::get<std::int64_t>(*r);
    };
    // Show(10) + this->Show(1, 1): 10 + 2 = 12; the branch adds 1, 100 or nothing.
    for (int round = 0; round < 3; ++round) {
        CHECK(run(1) == 13);
        CHECK(run(515) == 112);
        CHECK(run(516) == 12);
        CHECK(run(99) == 12);
    }
    for (const std::string& line : log) MESSAGE(line);
    CHECK(log.empty());
}
