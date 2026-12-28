// OpenEmery's OERules namespace from a script against a bound oe::sim::Simulation.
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
int Change()
{
    if (!OERules::Has("combat.return_fire") || OERules::Has("combat.nothing")) return 1;
    if (OERules::Get("combat.return_fire") != 1.0f || OERules::Get("combat.nothing") != 0.0f) return 2;
    if (!OERules::Set("combat.return_fire", 0.0f)) return 3;
    if (OERules::Get("combat.return_fire") != 0.0f) return 4;
    if (!OERules::Set("arrest.reach", 200.0f) || OERules::Get("arrest.reach") != 200.0f) return 5;
    if (OERules::Set("arrest.reach", -1.0f) || OERules::Set("combat.nothing", 1.0f)) return 6;
    if (OERules::Get("arrest.reach") != 200.0f) return 7;
    return 0;
}

int Lists()
{
    int count = OERules::Count();
    if (count < 100) return 1;
    if (!OERules::Has(OERules::Name(0)) || !OERules::Has(OERules::Name(count - 1))) return 2;
    if (OERules::Has(OERules::Name(-1)) || OERules::Has(OERules::Name(count))) return 3;
    return 0;
}

int Back()
{
    if (!OERules::Reset("arrest.reach") || OERules::Get("arrest.reach") != 150.0f) return 1;
    if (!OERules::Reset("arrest.reach") || OERules::Reset("combat.nothing")) return 2;
    OERules::ResetAll();
    if (OERules::Get("combat.return_fire") != 1.0f) return 3;
    return 0;
}

int Nulls()
{
    const char *none = 0;
    if (OERules::Set(none, 1.0f) || OERules::Has(none) || OERules::Reset(none)) return 1;
    if (OERules::Get(none) != 0.0f) return 2;
    return 0;
}
)";

std::int64_t rules_call(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: OERules reads, changes and resets the rules") {
    Simulation sim{SimSetup{}};
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto script = host.load_source("Scripts/OpenEmery/rules_api_test.script", kScript);
    REQUIRE(script);

    CHECK(rules_call(host, *script, "Nulls") == 0);
    CHECK(rules_call(host, *script, "Lists") == 0);
    CHECK(rules_call(host, *script, "Change") == 0);
    CHECK_FALSE(sim.combat_rules().return_fire);
    CHECK(rules_call(host, *script, "Back") == 0);
    CHECK(sim.changed_rules().empty());
    host.set_simulation(nullptr);
}
