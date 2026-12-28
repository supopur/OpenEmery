// The Has/Is/Get calls of the native namespaces and OEUnit (docs/modding/openemery-api.md).
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <utility>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, PlayerId{1}});
    return id;
}

int call(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn, {});
    REQUIRE_MESSAGE(r, r.error().message);
    return static_cast<int>(std::get<std::int64_t>(*r));
}

const char* kScript = R"(
int VehicleCalls()
{
    GameObjectList l("car");
    GameObject* v = l.GetObject(0);
    int mask = 0;
    if (OEUnit::IsSelectable(v) && !OEUnit::IsHighlighted(v) && !OEUnit::IsHeadLightOn(v)) mask |= 1;
    v->SetSelectable(false);
    v->EnableHeadLights(true);
    if (!OEUnit::IsSelectable(v) && OEUnit::IsHeadLightOn(v)) mask |= 2;
    if (OELights::GroupCount(v) == 2 && strcmp(OELights::GroupName(v, 1), "ta_right") == 0
        && strcmp(OELights::GroupName(v, 2), "") == 0) mask |= 4;
    if (OELights::HasBeacon(v, "") && OELights::HasBeacon(v, "c0/bar") && !OELights::HasBeacon(v, "bar")) mask |= 8;
    if (!OELights::IsBeaconFrozen(v, "c0/bar") && OELights::GetSync(v) == -1) mask |= 16;
    OELights::SetBeaconSpeed(v, 90.0f, "");
    OELights::FreezeBeacon(v, true, "c0/bar");
    OELights::SetSync(v, false);
    if (OELights::GetBeaconSpeed(v, "c0/bar") == 90.0f && OELights::IsBeaconFrozen(v, "c0/bar")
        && OELights::GetSync(v) == 0) mask |= 32;
    OETags::Add(v, "zulu");
    OETags::Add(v, "alpha");
    if (OETags::TagCount(v) == 2 && strcmp(OETags::GetTag(v, 0), "alpha") == 0
        && strcmp(OETags::GetTag(v, 2), "") == 0) mask |= 64;
    if (!OEPolice::IsEscaping(v) && !OETrapped::HasPerson(v) && !OEWater::HasTank(v)
        && !OEWater::HasSupply(v)) mask |= 128;
    return mask;
}

int PersonCalls()
{
    GameObjectList l("man");
    GameObject* p = l.GetObject(0);
    int mask = 0;
    if (!OEPolice::IsRioter(p) && OEPolice::GetRiotKind(p) == -1) mask |= 1;
    int crowd = OEPolice::CreateCrowd(p);
    OEPolice::SetCrowdBrawl(crowd, true);
    OEPolice::SetCrowdRecruit(crowd, 200.0f, 7, 1);
    if (OEPolice::IsCrowdBrawl(crowd) && OEPolice::GetCrowdRecruitMax(crowd) == 7
        && OEPolice::GetCrowdRecruitRiot(crowd) == 1 && !OEPolice::IsCrowdRioting(crowd)) mask |= 2;
    OEPolice::MakeRioter(p, 1);
    if (OEPolice::IsRioter(p) && OEPolice::GetRiotKind(p) == 1 && OEPolice::IsCrowdRioting(crowd)) mask |= 4;
    OEPolice::CalmRioter(p);
    if (!OEPolice::IsRioter(p)) mask |= 8;
    return mask;
}

int NullCalls()
{
    int mask = 0;
    if (!OEUnit::IsSelectable(NULL) && OEUnit::GetMaxPassengers(NULL) == 0) mask |= 1;
    if (!OELights::HasBeacon(NULL, "") && OELights::GetSync(NULL) == -1) mask |= 2;
    if (!OEPolice::IsRioter(NULL) && !OEWater::IsLinked(NULL, NULL)) mask |= 4;
    if (OECallout::GetActive(0) == 0 && OECallout::GetUrgency(5) == -1) mask |= 8;
    if (!OEUI::IsVisible(9) && !OETimer::IsPaused(9)) mask |= 16;
    return mask;
}
)";

} // namespace

TEST_CASE("script: the native query calls read what scripts and prototypes set") {
    SimSetup setup;
    model::UnitPrototype unit;
    unit.light_groups = {"ta_left", "ta_right"};
    unit.beacons = {"c0/bar"};
    setup.units["mod:prototypes/bar.e4p"] = unit;
    model::UnitPrototype man;
    man.person.emplace();
    setup.units["mod:prototypes/man.e4p"] = man;
    Simulation sim(std::move(setup));
    spawn(sim, ObjectKind::Vehicle, "mod:Prototypes/bar.e4p", "car", Vec3{100, 100, 0});
    spawn(sim, ObjectKind::Person, "mod:Prototypes/man.e4p", "man", Vec3{300, 100, 0});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("query_calls_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call(host, *sid, "VehicleCalls") == 255);
    CHECK(call(host, *sid, "PersonCalls") == 15);
    CHECK(call(host, *sid, "NullCalls") == 31);
}
