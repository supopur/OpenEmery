// OpenEmery's OEMap namespace from a script against a bound oe::sim::Simulation. Calls every
// function of map.json.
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
int g_entered = 0;
int g_left = 0;

void OnEntered(GameObject *Obj, int Sub, int User) { g_entered++; }
void OnLeft(GameObject *Obj, int Sub, int User) { g_left++; }

int Nulls()
{
    Vector v(0.0f, 0.0f, 0.0f);
    if (OEMap::CreateCircle(NULL, v, 100.0f) || OEMap::CreateBox("", v, v) || OEMap::RemoveArea(NULL)) return 1;
    if (OEMap::HasArea(NULL) || OEMap::SetAreaTerrain(NULL, NULL)) return 2;
    if (OEMap::CreatePath(NULL) || OEMap::AddPathPoint("none", v) || OEMap::RemovePath("none")) return 3;
    if (OEMap::SetPathLoop("none", true) || OEMap::HasPath(NULL) || OEMap::IsPathLoop("none")) return 4;
    if (OEMap::GetPathPointCount("none") != 0) return 5;
    if (OEMap::CreateSpawner("s", NULL) || OEMap::CreateSpawner("s", "none")) return 6;
    if (OEMap::AddSpawnPrototype("s", "car.e4p") || OEMap::SetSpawnerEnabled("s", true)) return 7;
    if (OEMap::SetSpawnerInterval("s", 5.0f) || OEMap::SetSpawnerLimit("s", 1)) return 8;
    if (OEMap::RemoveSpawner("s") || OEMap::HasSpawner(NULL) || OEMap::IsSpawnerEnabled("s")) return 9;
    if (OEMap::GetSpawnerInterval("s") != 0.0f || OEMap::GetSpawnerLimit("s") != 0) return 10;
    return 0;
}

int Make()
{
    OEEvent::Subscribe("EnteredArea", "OnEntered");
    OEEvent::Subscribe("LeftArea", "OnLeft");
    if (!OEMap::CreateCircle("cordon", Vector(0.0f, 0.0f, 0.0f), 200.0f)) return 1;
    if (OEMap::CreateCircle("cordon", Vector(0.0f, 0.0f, 0.0f), 200.0f)) return 2;
    if (!OEMap::CreateBox("yard", Vector(500.0f, 500.0f, 0.0f), Vector(700.0f, 700.0f, 0.0f))) return 3;
    if (!OEMap::HasArea("Cordon") || !OEMap::HasArea("yard")) return 4;
    if (OEMap::SetAreaTerrain("cordon", "no such type")) return 5;
    if (OEMap::GetAreaTerrain("cordon")[0] != 0) return 6;

    if (!OEMap::CreatePath("beat") || !OEMap::AddPathPoint("beat", Vector(0.0f, 1000.0f, 0.0f))) return 7;
    if (!OEMap::AddPathPoint("beat", Vector(900.0f, 1000.0f, 0.0f)) || !OEMap::SetPathLoop("beat", true)) return 8;
    if (!OEMap::HasPath("beat") || !OEMap::IsPathLoop("beat") || OEMap::GetPathPointCount("beat") != 2) return 9;
    PathList paths("beat");
    if (paths.GetNumPaths() != 1) return 10;

    if (!OEMap::CreateSpawner("walkers", "beat")) return 11;
    if (!OEMap::HasSpawner("walkers") || !OEMap::IsSpawnerEnabled("walkers")) return 12;
    if (OEMap::GetSpawnerLimit("walkers") != 1 || OEMap::GetSpawnerInterval("walkers") != 10.0f) return 13;
    if (OEMap::GetSpawnerPath("walkers")[0] != 'b') return 14;
    if (!OEMap::AddSpawnPrototype("walkers", "man.e4p")) return 15;
    if (!OEMap::SetSpawnerEnabled("walkers", false) || OEMap::IsSpawnerEnabled("walkers")) return 16;
    if (!OEMap::SetSpawnerInterval("walkers", 3.0f) || !OEMap::SetSpawnerLimit("walkers", 4)) return 17;
    if (OEMap::RemovePath("beat")) return 18;
    SpawnPointList points("walkers");
    if (points.GetNumSpawnPoints() != 1) return 19;
    return 0;
}

int Remove()
{
    if (g_entered != 1 || g_left != 0) return 1;
    if (!OEMap::RemoveArea("cordon") || OEMap::HasArea("cordon") || OEMap::RemoveArea("cordon")) return 2;
    if (!OEMap::RemoveSpawner("walkers") || OEMap::HasSpawner("walkers")) return 3;
    SpawnPointList points("walkers");
    if (points.GetNumSpawnPoints() != 0) return 4;
    if (!OEMap::RemovePath("beat") || OEMap::HasPath("beat")) return 5;
    PathList paths("beat");
    if (paths.GetNumPaths() != 0) return 6;
    return 0;
}

int After()
{
    return g_left == 1 ? 0 : 1;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: a script makes a cordon, a patrol path and a spawner and removes them") {
    SimSetup setup;
    setup.units["man.e4p"].mover_class = MoverClass::Civilian;
    Simulation sim(setup);
    sim.execute(cmd::Spawn{ObjectKind::Person, "man.e4p", "p", {0, 0, 0}, 0, kNoPlayer});

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto script = host.load_source("Scripts/OpenEmery/map_api_test.script", kScript);
    REQUIRE(script);

    CHECK(call_int(host, *script, "Nulls") == 0);
    CHECK(call_int(host, *script, "Make") == 0);
    sim.tick();
    sim.tick(); // hand out the events
    CHECK(call_int(host, *script, "Remove") == 0);
    sim.tick();
    sim.tick();
    CHECK(call_int(host, *script, "After") == 0);
    host.set_simulation(nullptr);
}
