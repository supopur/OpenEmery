// The script side of mod settings (`namespace OEConfig`), with the example mod.
#include "oe/codec/native/mod_config.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

int call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn, {});
    REQUIRE_MESSAGE(r, r.error().message);
    return static_cast<int>(std::get<std::int64_t>(*r));
}

std::string status(const Simulation& sim) {
    for (const auto& w : sim.world().script_ui().view(kHostPlayer)->widgets) {
        if (w.kind == model::WidgetKind::Label) {
            return w.text;
        }
    }
    return {};
}

} // namespace

TEST_CASE("script: OEConfig reads the settings") {
    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(std::filesystem::path(OE_TEST_MODS_DIR) / "oeconfig-example");
    REQUIRE(mount);
    vfs.add_mount("mod1", std::move(*mount));
    const auto layers = vfs.read_layers(codec::native::kModConfigFile);
    REQUIRE(layers.size() == 1);
    CHECK(layers[0].folder == "oeconfig-example");
    REQUIRE(layers[0].data);
    auto file = codec::native::read_mod_config(
        std::string_view(reinterpret_cast<const char*>(layers[0].data->data()), layers[0].data->size()),
        layers[0].folder);
    REQUIRE(file);
    CHECK(file->warnings.empty());
    REQUIRE(file->settings.size() == 5);

    Simulation sim(SimSetup{});
    for (auto& setting : file->settings) {
        if (setting.key == "example.units") {
            setting.value.integer = 9; // as the player saved it
        }
    }
    sim.declare_config(file->settings);
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    REQUIRE(host.start_mission("Scripts/Game/Mission/fp_freeplay.script"));
    CHECK(status(sim) == "Station 1: 9 units, Normal");

    const char* source = R"(
int Read()
{
    int mask = 0;
    if (OEConfig::Has("example.calls") && !OEConfig::Has("nothing")) mask |= 1;
    if (OEConfig::GetBool("example.calls") && OEConfig::GetInt("example.units") == 9) mask |= 2;
    if (OEConfig::GetFloat("example.speed") == 1.0f && OEConfig::GetInt("example.speed") == 1) mask |= 4;
    if (OEConfig::GetInt("example.level") == 1 && strcmp(OEConfig::GetString("example.level"), "Normal") == 0) mask |= 8;
    if (strcmp(OEConfig::GetString("example.station", "?"), "Station 1") == 0) mask |= 16;
    if (OEConfig::GetInt("nothing", 7) == 7 && OEConfig::GetBool("nothing", true)) mask |= 32;
    if (OEConfig::GetInt("example.station", 3) == 3 && strcmp(OEConfig::GetString("nothing", "d"), "d") == 0) mask |= 64;
    if (OEConfig::GetBool(NULL) == false && OEConfig::GetString(NULL) != NULL) mask |= 128;
    return mask;
}
)";
    auto sid = host.load_source("config_test.script", source);
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call_int(host, *sid, "Read") == 255);
    host.set_simulation(nullptr);
}

TEST_CASE("script: OEConfig typed rows and missing field fallbacks") {
    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(std::filesystem::path(OE_TEST_MODS_DIR) / "oeconfig-example");
    REQUIRE(mount);
    vfs.add_mount("mod1", std::move(*mount));
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    auto sid = (*host)->load_source("rows.script", R"(
int ReadRows() {
    int r = OEConfig::FindRow("units", "engine");
    if (r != 0 || OEConfig::RowCount("units") != 1) return 1;
    if (OEConfig::RowInt("units", r, "crew", 0) != 3) return 2;
    if (!OEConfig::RowBool("units", r, "blue", false)) return 3;
    if (OEConfig::RowFloat("units", r, "speed", 0.0f) != 2.5f) return 4;
    if (strcmp(OEConfig::RowString("units", r, "id", ""), "engine")) return 5;
    if (OEConfig::FindRow("units", "unknown") != -1) return 6;
    if (OEConfig::RowInt("units", -1, "crew", 7) != 7) return 7;
    if (OEConfig::RowInt("units", r, "blue", 8) != 8) return 8;
    return 0;
}
)");
    REQUIRE(sid);
    CHECK(call_int(**host, *sid, "ReadRows") == 0);
}
