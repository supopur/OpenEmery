// Game::* queries and settings through the legacy script API against a bound oe::sim::Simulation.
#include "oe/model/map.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
int CheckFreeplay()
{
    return Game::IsFreeplay() ? 1 : 0;
}

int CheckMultiplayer()
{
    return Game::IsMultiplayer() ? 1 : 0;
}

float CheckTime()
{
    return Game::GetTime();
}

void SetClock(int h, int m, int s)
{
    Game::SetTime(h, m, s);
}

int GetClockPacked()
{
    int h = -1, m = -1, s = -1;
    Game::GetTime(h, m, s);
    return h * 10000 + m * 100 + s;
}

float CheckTickDuration()
{
    return Game::GetLastTickDuration();
}

int CheckHasNamePrefix()
{
    if (!Game::HasNamePrefix("fire_engine_1", "FIRE_")) return -1;
    if (Game::HasNamePrefix("fire_engine_1", "police")) return -2;
    if (Game::HasNamePrefix("ab", "abcd")) return -3;
    return 1;
}

Actor FindActor(int id)
{
    Actor local = Game::GetActor(id);
    return &local;
}

int CheckGetActor(int id)
{
    Actor a = Game::GetActor(id);
    if (!a.IsValid()) return -1;
    if (!a.HasName("unit_alpha")) return -2;
    Actor returned = FindActor(id);
    if (!returned.IsValid() || returned.GetID() != id) return -5;
    Actor missing = Game::GetActor(999999);
    if (missing.IsValid()) return -3;
    Actor zero = Game::GetActor(0);
    if (zero.IsValid()) return -4;
    return 1;
}

float CheckGroundHeight(float x, float y)
{
    return Game::GetGroundHeight(x, y);
}

float CheckFloorHeight(float x, float y)
{
    return Game::GetFloorHeight(x, y);
}

int CheckIsWater(float x, float y)
{
    Vector v(x, y, 0.0f);
    return Game::IsWater(v) ? 1 : 0;
}

int CheckGameStringHit()
{
    char buf[32];
    bool ok = Game::GetGameString("UNIT_TLF", buf, 32);
    if (!ok) return -1;
    if (StrCompare(buf, "Fire Engine") != 0) return -2;
    char small[5];
    bool ok2 = Game::GetGameString("UNIT_TLF", small, 5);
    if (!ok2) return -3;
    if (StrCompare(small, "Fire") != 0) return -4;
    return 1;
}

int CheckOutputBuffers()
{
    char *key = "     ";
    char *value = "abcdefghijk";
    char array[5];
    snprintf(array, 5, "%s", "longer");
    if (StrCompare(array, "long") != 0) return -1;

    // A short write must not shrink the original allocation.
    snprintf(key, 5, "%s", "x");
    snprintf(key, 5, "van%u", 23);
    if (!Game::GetGameString(key, value, 6)) return -2;
    if (StrCompare(value, "123456") != 0) return -3;
    Vehicle v = Game::CreateVehicle("fleet", value);
    if (!v.IsValid() || !v.HasName("123456")) return -4;

    // A caller asking for more than fits still gets a terminated string.
    if (!Game::GetGameString("UNIT_TLF", key, 64)) return -5;
    if (StrCompare(key, "Fire ") != 0) return -6;
    snprintf(key, 64, "%s", "abcdef");
    if (StrCompare(key, "abcde") != 0) return -7;
    return 1;
}

int CheckGameStringMiss()
{
    char buf[32];
    bool ok = Game::GetGameString("MISSING_KEY", buf, 32);
    if (ok) return -1;
    if (StrCompare(buf, "MISSING_KEY") != 0) return -2;
    return 1;
}

float CheckEventFreq(float next_val)
{
    float initial = Game::GetGlobalEventFrequencyFactor();
    Game::SetGlobalEventFrequencyFactor(next_val);
    return initial;
}

float GetEventFreq()
{
    return Game::GetGlobalEventFrequencyFactor();
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn,
                      std::span<const Value> args = {}) {
    auto r = host.call_function(sid, fn, args);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

double call_float(LegacyScriptHost& host, ScriptId sid, const char* fn,
                  std::span<const Value> args = {}) {
    auto r = host.call_function(sid, fn, args);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<double>(*r));
    return std::get<double>(*r);
}

} // namespace

TEST_CASE("script: Game queries read simulation state, time of day, game strings and event frequency") {
    model::Map map;
    map.terrain.width = 17;
    map.terrain.height = 17;
    map.terrain.spacing = 256.0f;
    map.terrain.origin = {-2048.0f, -2048.0f};
    map.terrain.heights.assign(17 * 17, 125.0f);
    map.cell_grid.assign(256 * 256, 254); // all land
    // Mark a water band at y in [-128, +128] (rows 120..135).
    for (std::uint32_t r = 120; r <= 135; ++r) {
        for (std::uint32_t c = 0; c < 256; ++c) {
            map.cell_grid[r * 256 + c] = 253;
        }
    }

    SimSetup setup;
    setup.freeplay = true;
    Simulation sim(map, setup);
    const ObjectId unit_id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "unit_alpha", {0, 500, 125}, 0, PlayerId{1}});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_game_string([](std::string_view key) -> std::optional<std::string> {
        if (key == "van23") return "1234567";
        if (key == "UNIT_TLF") {
            return "Fire Engine";
        }
        return std::nullopt;
    });
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/Command/game_queries_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    CHECK(call_int(host, sid, "CheckFreeplay") == 1);
    CHECK(call_int(host, sid, "CheckMultiplayer") == 0);
    CHECK(call_float(host, sid, "CheckTickDuration") == doctest::Approx(0.05));
    CHECK(call_float(host, sid, "CheckTime") == doctest::Approx(0.0));
    sim.tick();
    sim.tick();
    CHECK(call_float(host, sid, "CheckTime") == doctest::Approx(0.10));

    // SetTime -> GetTime(h, m, s) through cmd::SetTimeOfDay, ticking past midnight.
    const Value hms[] = {std::int64_t{23}, std::int64_t{59}, std::int64_t{59}};
    REQUIRE(host.call_function(sid, "SetClock", hms));
    CHECK(call_int(host, sid, "GetClockPacked") == 235959);
    for (int i = 0; i < 20; ++i) { // 1.0 s
        sim.tick();
    }
    CHECK(call_int(host, sid, "GetClockPacked") == 0);

    CHECK(call_int(host, sid, "CheckHasNamePrefix") == 1);

    const Value id_arg = static_cast<std::int64_t>(unit_id.value);
    CHECK(call_int(host, sid, "CheckGetActor", std::span(&id_arg, 1)) == 1);

    const Value xy[] = {0.0, 500.0};
    CHECK(call_float(host, sid, "CheckGroundHeight", xy) == doctest::Approx(125.0));
    CHECK(call_float(host, sid, "CheckFloorHeight", xy) == doctest::Approx(125.0));

    const Value water_xy[] = {0.0, 0.0};
    const Value land_xy[] = {0.0, 500.0};
    CHECK(call_int(host, sid, "CheckIsWater", water_xy) == 1);
    CHECK(call_int(host, sid, "CheckIsWater", land_xy) == 0);

    CHECK(call_int(host, sid, "CheckGameStringHit") == 1);
    CHECK(call_int(host, sid, "CheckOutputBuffers") == 1);
    CHECK(call_int(host, sid, "CheckGameStringMiss") == 1);

    const Value next_freq = 2.5;
    CHECK(call_float(host, sid, "CheckEventFreq", std::span(&next_freq, 1)) == doctest::Approx(1.0));
    CHECK(call_float(host, sid, "GetEventFreq") == doctest::Approx(2.5));
    // Reset to default so other tests see 1.0f.
    const Value default_freq = 1.0;
    call_float(host, sid, "CheckEventFreq", std::span(&default_freq, 1));

    // Non-freeplay simulation reports IsFreeplay() == false.
    SimSetup online;
    online.multiplayer = true;
    Simulation mission_sim(online);
    host.set_simulation(&mission_sim);
    CHECK(call_int(host, sid, "CheckMultiplayer") == 1);
    CHECK(call_int(host, sid, "CheckFreeplay") == 0);

    host.set_simulation(nullptr);
}

TEST_CASE("script: Game::GetGameString falls back to key when no lookup hook is set") {
    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    auto sid_res = host.load_source("Scripts/Game/Command/game_queries_no_hook.script", kScript);
    REQUIRE(sid_res);
    CHECK(call_int(host, *sid_res, "CheckGameStringMiss") == 1);
}
