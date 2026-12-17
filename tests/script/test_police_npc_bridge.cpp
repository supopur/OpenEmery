// OEPolice crowds, rioters and active shooters against a bound oe::sim::Simulation (docs/modding/
// openemery-api.md "OEPolice", docs/sim.md "Gangsters and crowds"), and Person::IsHostage.
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

SimSetup setup() {
    SimSetup s;
    model::UnitPrototype gangster;
    gangster.person = model::PersonPrototype{};
    gangster.person->role = 3;
    s.units["gangster.e4p"] = gangster;
    return s;
}

ObjectId spawn(Simulation& sim, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, proto, name, at, 0, kNoPlayer});
    return id;
}

const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int Crowds()
{
    GameObject *a = Find("a");
    GameObject *b = Find("b");
    if (OEPolice::IsCrowd(1)) return -1;
    int id = OEPolice::CreateCrowd(a);
    if (id <= 0 || !OEPolice::IsCrowd(id)) return -2;
    OEPolice::JoinCrowd(id, b);
    if (OEPolice::GetCrowdSize(id) != 2) return -3;
    if (OEPolice::GetCrowd(b) != id) return -4;
    if (OEPolice::GetCrowdLeader(id)->GetID() != a->GetID()) return -5;
    OEPolice::SetCrowdLeader(id, b);
    if (OEPolice::GetCrowdLeader(id)->GetID() != b->GetID()) return -6;
    GameObjectList members = OEPolice::GetCrowdMembers(id);
    if (members.GetNumObjects() != 2) return -7;
    OEPolice::SetCrowdMood(id, 0.25f);
    OEPolice::AddCrowdMood(id, 0.5f);
    if (OEPolice::GetCrowdMood(id) < 0.74f || OEPolice::GetCrowdMood(id) > 0.76f) return -8;
    OEPolice::AddCrowdMood(id, 5.0f);
    if (OEPolice::GetCrowdMood(id) != 1.0f) return -9;
    Vector c = OEPolice::GetCrowdCentre(id);
    if (c.x != 200.0f) return -10; // the leader's position
    OEPolice::MakeRioter(a, OEPolice::RIOT_STONES);
    Person pa(a);
    if (pa.GetRole() != ROLE_GANGSTER || pa.GetBehaviour() != BEHAVIOUR_GANGSTER_THROWSTONES) return -11;
    OEPolice::CalmRioter(a);
    if (pa.GetRole() != ROLE_CIVILIAN) return -12;
    OEPolice::RiotCrowd(id, OEPolice::RIOT_FISTS);
    if (pa.GetBehaviour() != BEHAVIOUR_GANGSTER_FISTFIGHT) return -13;
    OEPolice::CalmCrowd(id);
    if (pa.GetRole() != ROLE_CIVILIAN) return -14;
    OEPolice::LeaveCrowd(a);
    if (OEPolice::GetCrowd(a) != 0 || OEPolice::GetCrowdSize(id) != 1) return -15;
    OEPolice::SetCrowdRecruit(id, 1000.0f, 5);
    OEPolice::SetCrowdBrawl(id, true);
    OEPolice::SetCrowdMolotovChance(id, 0.5f);
    OEPolice::SetCrowdMolotovInterval(id, 10.0f);
    OEPolice::SetCrowdMoodRate(id, -0.1f);
    OEPolice::DisperseCrowd(id, Vector(0.0f, 0.0f, 0.0f), 1000.0f);
    if (OEPolice::IsCrowd(id)) return -16;
    if (OEPolice::GetCrowdSize(id) != 0 || OEPolice::GetCrowdLeader(id) != NULL) return -17;
    int other = OEPolice::CreateCrowd();
    if (other <= id) return -18;
    OEPolice::RemoveCrowd(other);
    if (OEPolice::IsCrowd(other)) return -19;
    return 1;
}

int Shooter()
{
    GameObject *g = Find("g");
    if (OEPolice::IsActiveShooter(g) || OEPolice::GetShooterState(g) != -1) return -1;
    OEPolice::SetActiveShooter(g, true, 3000.0f, 0.5f, true);
    if (!OEPolice::IsActiveShooter(g)) return -2;
    if (OEPolice::GetShooterState(g) != 0 || OEPolice::GetShooterVictims(g) != 0) return -3;
    OEPolice::SetShooterSightAngle(g, 120.0f);
    Person p(g);
    if (p.GetRole() != ROLE_GANGSTER) return -4;
    OEPolice::SetActiveShooter(g, false);
    if (OEPolice::IsActiveShooter(g)) return -5;
    OEPolice::SetActiveShooter(NULL);
    return 1;
}

int Hostage()
{
    Person p(Find("a"));
    if (p.IsHostage()) return -1;
    p.SetBehaviour(BEHAVIOUR_CIVILIAN_HOSTAGE);
    if (!p.IsHostage()) return -2;
    p.SetBehaviour(BEHAVIOUR_CIVILIAN_NORMAL);
    if (p.IsHostage()) return -3;
    return 1;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: OEPolice crowds, rioters, active shooters and IsHostage") {
    Simulation sim(setup());
    const ObjectId a = spawn(sim, "", "a", {0, 0, 0});
    const ObjectId b = spawn(sim, "", "b", {200, 0, 0});
    const ObjectId g = spawn(sim, "gangster.e4p", "g", {0, 3000, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/Command/police_npc_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    CHECK(call_int(host, sid, "Crowds") == 1);
    CHECK_FALSE(sim.persons().find(a)->fleeing); // had left the crowd
    CHECK(sim.persons().find(b)->fleeing);        // dispersed
    CHECK(call_int(host, sid, "Shooter") == 1);
    CHECK_FALSE(sim.is_active_shooter(g));
    CHECK(call_int(host, sid, "Hostage") == 1);
}
