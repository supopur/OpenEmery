// OpenEmery's OEPlayers from a script against a bound oe::sim::Simulation. Calls every function
// of api/openemery/players.json, and reads a PlayerLeft event.
#include "../sim/sim_test_maps.hpp"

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
int g_left = 0;

void OnLeft(GameObject *Obj, int Sub, int User)
{
    if (OEEvent::GetInt() == 2 && !OEPlayers::IsConnected(2)) g_left++;
}

int Left()
{
    return g_left;
}

int Nobody()
{
    if (OEPlayers::Count() != 0 || OEPlayers::Get(0) != 0 || OEPlayers::GetHost() != 0) return 1;
    if (OEPlayers::IsConnected(1) || OEPlayers::IsConnected(-3)) return 2;
    if (StrCompare(OEPlayers::GetName(99), "") != 0) return 3;
    OEEvent::Subscribe("PlayerLeft", "OnLeft");
    return 0;
}

int Two()
{
    if (OEPlayers::Count() != 2 || OEPlayers::Get(0) != 1 || OEPlayers::Get(1) != 2) return 1;
    if (OEPlayers::Get(2) != 0 || OEPlayers::Get(-1) != 0) return 2;
    if (StrCompare(OEPlayers::GetName(2), "Petr") != 0) return 3;
    if (!OEPlayers::IsConnected(2) || OEPlayers::GetHost() != 1) return 4;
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

TEST_CASE("script: OEPlayers lists who is in the game") {
    Simulation sim(SimSetup{});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("players_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "Nobody") == 0);
    sim.execute(cmd::JoinPlayer{kHostPlayer, "Jana"});
    sim.execute(cmd::JoinPlayer{PlayerId{2}, "Petr"});
    CHECK(call_int(host, *sid, "Two") == 0);
    sim.execute(cmd::LeavePlayer{PlayerId{2}});
    sim.tick();
    CHECK(call_int(host, *sid, "Left") == 1); // the handler ran in the tick
}
