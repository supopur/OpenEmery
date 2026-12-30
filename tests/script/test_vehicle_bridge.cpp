// OpenEmery's OEVehicle namespace from a script against a bound oe::sim::Simulation. Calls every
// function of vehicle.json.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int Nulls()
{
    GameObject *None = NULL;
    GameObject *P = Find("p");
    if (OEVehicle::SetAcceleration(None, 100.0f) || OEVehicle::SetBraking(P, 100.0f)) return 1;
    if (OEVehicle::SetTurningRadius(None, 200.0f) || OEVehicle::SetCornerGrip(P, 100.0f)) return 2;
    if (OEVehicle::SetResponseApproach(None, 1.0f) || OEVehicle::SetResponseYield(P, false)) return 3;
    if (OEVehicle::ResetHandling(None)) return 4;
    if (OEVehicle::GetAcceleration(None) != 0.0f || OEVehicle::GetBraking(P) != 0.0f) return 5;
    if (OEVehicle::GetTurningRadius(None) != 0.0f || OEVehicle::GetCornerGrip(None) != 0.0f) return 6;
    if (OEVehicle::GetResponseApproach(None) != 0.0f || OEVehicle::GetResponseYield(None)) return 7;
    if (OEVehicle::GetSpeed(None) != 0.0f || OEVehicle::GetResponse(P) != 0 || OEVehicle::IsBlocked(None)) return 8;
    if (OEVehicle::GetBlocker(None) != NULL || OEVehicle::GetDestination(None).x != 0.0f) return 9;
    if (OEVehicle::Hitch(None, "hook", P, "pin") || OEVehicle::Unhitch(None)) return 10;
    if (OEVehicle::SetAxle(None, "axle") || OEVehicle::GetTrailer(None) != NULL) return 11;
    return 0;
}

int Hitching()
{
    GameObject *A = Find("a");
    GameObject *B = Find("b");
    if (OEVehicle::Hitch(A, "nothing", B, "pin")) return 1;
    if (OEVehicle::SetAxle(B, "axle") || OEVehicle::GetTrailer(A) != NULL) return 2;
    if (!OEVehicle::Hitch(A, "hook", B, "pin", -90.0f, 90.0f)) return 3;
    if (OEVehicle::GetTrailer(A) == NULL) return 4;
    if (!OEVehicle::SetAxle(B, "axle")) return 5;
    if (!OEVehicle::Unhitch(B) || OEVehicle::GetTrailer(A) != NULL) return 6;
    return 0;
}

int Values()
{
    GameObject *A = Find("a");
    if (OEVehicle::GetBraking(A) != 500.0f || OEVehicle::GetTurningRadius(A) != 180.0f) return 1;
    if (OEVehicle::GetCornerGrip(A) != 450.0f || !OEVehicle::GetResponseYield(A)) return 2;
    if (!OEVehicle::SetAcceleration(A, 300.0f) || OEVehicle::GetAcceleration(A) != 300.0f) return 3;
    if (!OEVehicle::SetBraking(A, 700.0f) || OEVehicle::GetBraking(A) != 700.0f) return 4;
    if (!OEVehicle::SetTurningRadius(A, 400.0f) || OEVehicle::GetTurningRadius(A) != 400.0f) return 5;
    if (!OEVehicle::SetCornerGrip(A, 600.0f) || OEVehicle::GetCornerGrip(A) != 600.0f) return 6;
    if (OEVehicle::SetBraking(A, -1.0f)) return 7;
    if (!OEVehicle::SetResponseApproach(A, 100.0f) || OEVehicle::GetResponseApproach(A) != 100.0f) return 8;
    if (!OEVehicle::SetResponseYield(A, false) || OEVehicle::GetResponseYield(A)) return 9;
    if (!OEVehicle::ResetHandling(A) || OEVehicle::GetBraking(A) != 500.0f) return 10;
    if (!OEVehicle::GetResponseYield(A) || OEVehicle::GetResponseApproach(A) != 2500.0f) return 11;
    if (OEVehicle::GetSpeed(A) != 0.0f || OEVehicle::GetResponse(A) != 0 || OEVehicle::IsBlocked(A)) return 12;
    if (OEVehicle::GetBlocker(A) != NULL || OEVehicle::GetDestination(A).x != 0.0f) return 13;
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

TEST_CASE("script: OEVehicle sets, reads and resets how one vehicle drives") {
    Simulation sim{SimSetup{}};
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "a", {0, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "p.e4p", "p", {0, 500, 0}, 0, kNoPlayer});

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto script = host.load_source("Scripts/OpenEmery/vehicle_api_test.script", kScript);
    REQUIRE(script);

    CHECK(call_int(host, *script, "Nulls") == 0);
    CHECK(call_int(host, *script, "Values") == 0);
    host.set_simulation(nullptr);
}

TEST_CASE("script: OEVehicle hitches two vehicles at their position markers") {
    const auto dir = std::filesystem::temp_directory_path() / "oe_test_hitch_markers";
    std::filesystem::create_directories(dir);
    {
        std::ofstream out(dir / "car.oemarkers.toml", std::ios::binary);
        out << "schema = 1\n";
        const auto marker = [&](const char* name, int x) {
            out << "[[marker]]\nname = \"" << name << "\"\nx = " << x << "\ny = 0\nz = 0\nyaw = 0\n";
        };
        marker("hook", -100);
        marker("pin", 120);
        marker("axle", -80);
    }
    Simulation sim{SimSetup{}};
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "a", {0, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "b", {0, 900, 0}, 0, kNoPlayer});

    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(dir);
    REQUIRE(mount);
    vfs.add_mount("test", std::move(*mount));
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto script = host.load_source("Scripts/OpenEmery/hitch_test.script", kScript);
    REQUIRE(script);
    CHECK(call_int(host, *script, "Hitching") == 0);
    host.set_simulation(nullptr);
    std::filesystem::remove_all(dir);
}
