// OpenEmery's OETraffic namespace, from a script against a bound oe::sim::Simulation. Calls
// every function of traffic.json.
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
int Nothing()
{
    GameObject *None = NULL;
    Vector v(0.0f, 0.0f, 0.0f);
    if (OETraffic::ClosureCount() != 0 || OETraffic::IsRoadClosed(v)) return 1;
    if (OETraffic::CloseRoad(v, v, OETraffic::ALL) != 0) return 2;
    if (OETraffic::CloseRoadsIn(v, -1.0f, OETraffic::TRAFFIC) != 0) return 3;
    if (OETraffic::CloseRoadsIn(v, 500.0f, 0) != 0 || OETraffic::OpenRoad(1)) return 4;
    if (OETraffic::FindRoute(None, v) != 0 || OETraffic::RouteLength() != 0.0f) return 5;
    if (OETraffic::RoutePoint(0).x != 0.0f || OETraffic::RoutePoint(-1).y != 0.0f) return 6;
    if (OETraffic::SignalCount() != 0 || OETraffic::NearestSignal(v, 100.0f) != -1) return 7;
    if (OETraffic::SignalPosition(0).x != 0.0f) return 8;
    if (OETraffic::SetSignalPhase(0, 0, 5.0f) || OETraffic::SetSignalMode(0, OETraffic::OFF)) return 9;
    if (OETraffic::GetSignalMode(0) != -1 || OETraffic::GetSignalPhase(0) != -1) return 10;
    if (OETraffic::GetSignalPhaseCount(0) != -1 || OETraffic::GetSignalStep(0) != -1) return 11;
    return 0;
}

int Switch()
{
    if (OETraffic::IsEnabled()) return 1;
    if (!OETraffic::SetEnabled(true) || !OETraffic::IsEnabled()) return 2;
    if (!OETraffic::SetEnabled(false) || OETraffic::IsEnabled()) return 3;
    return 0;
}
)";

} // namespace

TEST_CASE("script: the traffic calls refuse bad input and switch traffic on and off") {
    Simulation sim{SimSetup{}};
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto script = host.load_source("Scripts/OpenEmery/traffic_api_test.script", kScript);
    REQUIRE(script);
    for (const char* name : {"Nothing", "Switch"}) {
        auto r = host.call_function(*script, name);
        REQUIRE_MESSAGE(r, name);
        REQUIRE(std::holds_alternative<std::int64_t>(*r));
        CHECK_MESSAGE(std::get<std::int64_t>(*r) == 0, name);
    }
    host.set_simulation(nullptr);
}
