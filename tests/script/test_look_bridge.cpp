// OpenEmery's OELook (light and colour settings) from a script against a bound oe::sim::Simulation.
// Calls every function of api/openemery/look.json.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

TEST_CASE("script: OELook sets, reads and lets go of look settings") {
    Simulation sim(SimSetup{});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("look_test.script", R"(
int Set()
{
    OELook::Set("grade.saturation", 0.25);
    OELook::SetColor("light.sun_color", 1.0, 0.5, 0.25, 0.0);
    OELook::Set("grade.no_such_thing", 1.0);
    int mask = 0;
    if (OELook::IsSet("grade.saturation") && OELook::Get("grade.saturation") == 0.25) mask |= 1;
    if (OELook::IsSet("light.sun_color") && OELook::Get("light.sun_color") == 1.0) mask |= 2;
    if (!OELook::IsSet("grade.contrast") && OELook::Get("grade.contrast") == 1.0) mask |= 4;
    OELook::Clear("grade.saturation");
    if (!OELook::IsSet("grade.saturation")) mask |= 8;
    OELook::ClearAll();
    if (!OELook::IsSet("light.sun_color")) mask |= 16;
    return mask;
}
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    auto r = (*host)->call_function(*sid, "Set");
    REQUIRE(r);
    CHECK(std::get<std::int64_t>(*r) == 31);
    CHECK(sim.look_overrides().empty());
    (*host)->set_simulation(nullptr);
}
