// OEEconomy and OEProfile from a script against a bound oe::sim::Simulation. Calls every function
// of economy.json and profile.json.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/fleet.hpp"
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
int g_changes = 0;
int g_change = 0;
int g_bought = 0;
int g_sold = 0;

void OnMoney(GameObject *Obj, int Sub, int User)
{
    g_changes++;
    g_change = OEEvent::GetInt2();
}
void OnBought(GameObject *Obj, int Sub, int User)
{
    if (strcmp(OEEvent::GetText(), "RW") == 0) g_bought++;
}
void OnSold(GameObject *Obj, int Sub, int User)
{
    g_sold++;
}

int Money()
{
    OEEvent::Subscribe("MoneyChanged", "OnMoney");
    OEEvent::Subscribe("UnitBought", "OnBought");
    OEEvent::Subscribe("UnitSold", "OnSold");
    if (!OEEconomy::AddMoney(1000) || OEEconomy::GetMoney() != 1000) return 1;
    if (OEEconomy::Spend(1001) || OEEconomy::Spend(-1) || OEEconomy::GetMoney() != 1000) return 2;
    if (!OEEconomy::Spend(100) || OEEconomy::GetMoney() != 900) return 3;
    return 0;
}

int Units()
{
    if (!OEEconomy::HasFleet() || OEEconomy::UnitCount() != 1) return 1;
    if (strcmp(OEEconomy::UnitId(0), "RW") != 0 || strcmp(OEEconomy::UnitId(1), "") != 0) return 2;
    if (OEEconomy::GetOwned("rw") != 2 || OEEconomy::GetDeployed("RW") != 0) return 3;
    if (OEEconomy::GetPrice("RW") != 100 || OEEconomy::GetSalePrice("RW") != 50) return 4;
    if (OEEconomy::GetOwned("NOPE") != 0 || OEEconomy::GetOwned(NULL) != 0 || OEEconomy::Buy(NULL)) return 5;
    if (!OEEconomy::Buy("RW") || OEEconomy::GetOwned("RW") != 3) return 6;
    if (!OEEconomy::Sell("RW") || OEEconomy::GetOwned("RW") != 2) return 7;
    if (!OEEconomy::SetOwned("RW", 5) || OEEconomy::GetOwned("RW") != 5 || OEEconomy::SetOwned("RW", -1)) return 8;
    if (!OEEconomy::SetPrice("RW", 7, 3) || OEEconomy::GetPrice("RW") != 7 || OEEconomy::SetPrice("RW", -1, 0)) return 9;
    if (!OEEconomy::IsUnitAvailable("RW")) return 10;
    if (!OEEconomy::SetUnitAvailable("RW", false) || OEEconomy::IsUnitAvailable("RW")) return 11;
    if (OEEconomy::Buy("RW") || !OEEconomy::SetUnitAvailable("RW", true)) return 12;
    if (OEEconomy::EndFreeplay() || OEEconomy::IsFreeplayOver()) return 13; // not free play
    return 0;
}

int Profile()
{
    if (OEProfile::Has("kh.score") || OEProfile::GetInt("kh.score", 4) != 4) return 1;
    if (!OEProfile::SetInt("kh.score", 9) || OEProfile::GetInt("kh.score") != 9) return 2;
    if (!OEProfile::SetFloat("kh.f", 1.5f) || OEProfile::GetFloat("kh.f") != 1.5f) return 3;
    if (!OEProfile::SetBool("kh.b", true) || !OEProfile::GetBool("kh.b")) return 4;
    if (!OEProfile::SetString("kh.s", "hi") || strcmp(OEProfile::GetString("kh.s"), "hi") != 0) return 5;
    if (OEProfile::GetInt("kh.s", -1) != -1) return 6; // another type
    if (strcmp(OEProfile::GetString("kh.none", "d"), "d") != 0) return 7;
    if (!OEProfile::Has("kh.score") || !OEProfile::Remove("kh.score") || OEProfile::Remove("kh.score")) return 8;
    if (OEProfile::SetInt(NULL, 1) || OEProfile::SetInt("", 1) || OEProfile::SetString("kh.s", NULL)) return 9;
    return 0;
}

int Seen()
{
    return g_changes >= 2 && g_bought == 1 && g_sold == 1 ? 0 : 1000 * g_changes + 10 * g_bought + g_sold;
}
)";

int call_int(LegacyScriptHost& host, ScriptId id, const char* name) {
    auto r = host.call_function(id, name);
    REQUIRE_MESSAGE(r, name);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return static_cast<int>(std::get<std::int64_t>(*r));
}

} // namespace

TEST_CASE("script: OEEconomy and OEProfile") {
    Simulation sim(SimSetup{});
    Fleet fleet;
    fleet.active = true;
    fleet.parking = 10;
    fleet.units.push_back(FleetUnit{"RW", 2, 0, 100, 50});
    sim.execute(cmd::SetFleet{fleet});

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto script = host.load_source("Scripts/OpenEmery/economy_test.script", kScript);
    REQUIRE_MESSAGE(script, script.error().message);
    CHECK(call_int(host, *script, "Money") == 0);
    CHECK(call_int(host, *script, "Units") == 0);
    CHECK(call_int(host, *script, "Profile") == 0);
    sim.tick();
    CHECK(call_int(host, *script, "Seen") == 0);
    // No file of a mounted folder: the key's part before the dot names the mod.
    REQUIRE(sim.profile_mod_count() == 1);
    CHECK(sim.profile_mod_name(0) == "kh");
    host.set_simulation(nullptr);
}

TEST_CASE("script: OEProfile keeps values under the folder the script came from") {
    const auto root = std::filesystem::temp_directory_path() / "oe_profile_bridge_test" / "Profile Mod";
    std::filesystem::remove_all(root.parent_path());
    std::filesystem::create_directories(root / "Scripts" / "OpenEmery");
    std::ofstream(root / "Scripts" / "OpenEmery" / "save.script")
        << "int Save() { return OEProfile::SetInt(\"other.key\", 1) ? 0 : 1; }\n";
    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(root);
    REQUIRE(mount);
    vfs.add_mount("mod1", std::move(*mount));
    Simulation sim(SimSetup{});
    {
        auto host_res = LegacyScriptHost::create(vfs);
        REQUIRE(host_res);
        LegacyScriptHost& host = **host_res;
        host.set_simulation(&sim);
        auto script = host.load("Scripts/OpenEmery/save.script");
        REQUIRE_MESSAGE(script, script.error().message);
        CHECK(call_int(host, *script, "Save") == 0);
        host.set_simulation(nullptr);
    }
    REQUIRE(sim.profile_mod_count() == 1);
    CHECK(sim.profile_mod_name(0) == "profile_mod");
    std::filesystem::remove_all(root.parent_path());
}
