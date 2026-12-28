// OpenEmery's OE namespace (api/openemery/core.json), and that the setters of the other native
// namespaces say whether the simulation took the command (docs/modding/openemery-api.md).
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
int Features()
{
    if (OE::ApiVersion() != 1) return 1;
    if (!OE::HasFeature("OE") || !OE::HasFeature("OEWater") || !OE::HasFeature("OEWater::Connect")) return 2;
    if (!OE::HasFeature("OE::HasFeature")) return 3;
    if (OE::HasFeature("oewater") || OE::HasFeature("OEWater::connect") || OE::HasFeature("OENothing")) return 4;
    if (OE::HasFeature("") || OE::HasFeature(NULL) || OE::HasFeature("::") || OE::HasFeature("OEWater::")) return 5;
    if (OE::HasFeature("::Connect") || OE::HasFeature("include")) return 6;
    return 0;
}

GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int Water()
{
    GameObject *V = Find("v");
    GameObject *S = Find("s");
    if (OEWater::SetValve(V, 0, true) || OEWater::Refill(V)) return 1;
    if (!OEWater::Configure(V, 1000.0f, 0.0f, 500.0f, 8.0f)) return 2;
    if (OEWater::Configure(V, 1000.0f, 0.0f, 500.0f, 8.0f)) return 3;
    if (!OEWater::Refill(V)) return 4;
    if (OEWater::SetValve(V, -1, true) || OEWater::SetValve(V, 0, true)) return 5;
    if (OEWater::SetLevels(V, 10.0f, 0.0f) || OEWater::RemoveSupply(V)) return 6;
    if (!OEWater::Supply(S, 1000.0f, 0.0f, 500.0f, 8.0f, 1)) return 7;
    if (OEWater::Supply(S, 1000.0f, 0.0f, 500.0f, 8.0f, 1) || !OEWater::SetLevels(S, 10.0f, 0.0f)) return 8;
    if (!OEWater::RemoveSupply(S) || OEWater::RemoveSupply(S)) return 9;
    if (OEAerial::Order(V, "stop")) return 10;
    return 0;
}

int Others()
{
    GameObject *V = Find("v");
    if (!OETags::Add(V, "a") || !OETags::Add(V, "a") || !OETags::Remove(V, "a") || OETags::Remove(V, "a")) return 1;
    if (!OEData::SetInt(V, "n", 3) || !OEData::Remove(V, "n") || OEData::Remove(V, "n")) return 2;
    if (!OEData::SetGlobalBool("g", true) || OEData::SetPlayerInt(0, "p", 1)) return 3;
    if (!OELights::SetGroup(V, "g", true) || OELights::SetGroup(V, "", true)) return 4;
    if (OEPolice::SetCrowdMood(99, 0.5f) || OEPolice::LeaveCrowd(V)) return 5;
    return 0;
}

int Nulls()
{
    GameObject *None = NULL;
    if (OEWater::Configure(None, 1.0f, 0.0f, 1.0f, 1.0f) || OEWater::Connect(None, None, "C", 10.0f, 100.0f, 0, 1.0f)) return 1;
    if (OEWater::Disconnect(None) || OEAerial::Order(None, "stop") || OELights::AllOff(None)) return 2;
    if (OEPolice::Escape(None, 1.0f) || OEPolice::GiveUp(None, 1.0f) || OETags::Add(None, "a")) return 3;
    if (OEData::SetInt(None, "n", 1)) return 4;
    return 0;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

void spawn(Simulation& sim, const char* name, Vec3 at) {
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", name, at, 0, kNoPlayer});
}

} // namespace

TEST_CASE("script: OE::HasFeature and native setters that report refusals") {
    SimSetup setup;
    setup.units["car.e4p"] = model::UnitPrototype{};
    Simulation sim(setup);
    spawn(sim, "v", {0, 0, 0});
    spawn(sim, "s", {1000, 0, 0});

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto script = host.load_source("Scripts/OpenEmery/api_cleanup_test.script", kScript);
    REQUIRE(script);

    CHECK(call_int(host, *script, "Features") == 0);
    CHECK(call_int(host, *script, "Nulls") == 0);
    CHECK(call_int(host, *script, "Water") == 0);
    CHECK(call_int(host, *script, "Others") == 0);
    host.set_simulation(nullptr);
}
