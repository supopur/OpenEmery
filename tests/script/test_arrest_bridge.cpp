// Legacy arrest functions against a bound oe::sim::Simulation: a script arrests, leads,
// links and releases a person.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, const char* name, Vec3 at, PlayerId owner) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p.e4p", name, at, 0, owner});
    return id;
}

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

void run(Simulation& sim, float seconds) {
    for (int i = 0; i < static_cast<int>(seconds / sim.dt()); ++i) {
        sim.tick();
    }
}

const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int Before()
{
    Person cop(Find("cop"));
    Person crook(Find("crook"));
    if (cop.IsLinkedWithPerson() || crook.IsArrested()) return -1;
    if (cop.GetArrestedID() != -1 || cop.GetArrested().IsValid()) return -2;
    if (crook.GetState() != PERSONSTATE_NORMAL) return -3;
    return 1;
}

int Arrest()
{
    GameObject *cop = Find("cop");
    Actor *crook = Find("crook");
    cop->PushActionMove(ACTION_NEWLIST, crook, TARGET_FOLLOW);
    cop->PushActionArrest(ACTION_APPEND, crook, false);
    return cop->GetNumActions();
}

int Arrested()
{
    Person cop(Find("cop"));
    Person crook(Find("crook"));
    if (!cop.IsLinkedWithPerson() || !crook.IsLinkedWithPerson() || !crook.IsArrested()) return -1;
    if (cop.GetArrestedID() != crook.GetID()) return -2;
    if (cop.GetArrested().GetID() != crook.GetID()) return -3;
    if (cop.IsLinkedWithContaminatedPerson()) return -4;
    crook.Contaminate(CONTAMINATION_BIOLOGICAL);
    if (!cop.IsLinkedWithContaminatedPerson()) return -5;
    return 1;
}

int Release()
{
    GameObject *cop = Find("cop");
    cop->PushActionRelease(ACTION_NEWLIST);
    return 1;
}

int Released()
{
    Person cop(Find("cop"));
    Person crook(Find("crook"));
    if (cop.IsLinkedWithPerson() || crook.IsLinkedWithPerson() || crook.IsArrested()) return -1;
    return 1;
}

int Link()
{
    Person crook(Find("crook"));
    Find("cop")->PushActionLinkPerson(ACTION_NEWLIST, &crook);
    return 1;
}

int Linked()
{
    Person cop(Find("cop"));
    Person crook(Find("crook"));
    if (!cop.IsLinkedWithPerson() || !crook.IsLinkedWithPerson() || crook.IsArrested()) return -1;
    return 1;
}

int Hurt()
{
    Person crook(Find("crook"));
    crook.Hurt(INJUREREASON_SHOT, 2000.0f);
    if (crook.GetState() != PERSONSTATE_INJURED) return -1;
    crook.Kill(INJUREREASON_SHOT);
    if (crook.GetState() != PERSONSTATE_DEAD) return -2;
    return 1;
}
)";

} // namespace

TEST_CASE("script: a person is arrested, led, released and linked") {
    SimSetup setup;
    model::UnitPrototype p;
    p.person = model::PersonPrototype{};
    setup.units["p.e4p"] = p;
    Simulation sim(setup);
    const ObjectId cop = spawn(sim, "cop", {0, 0, 0}, PlayerId{1});
    const ObjectId crook = spawn(sim, "crook", {500, 0, 0}, kNoPlayer);

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto host = std::move(*host_res);
    host->set_simulation(&sim);
    auto sid = host->load_source("Scripts/Game/Command/arrest_test.script", kScript);
    REQUIRE(sid);

    CHECK(call_int(*host, *sid, "Before") == 1);
    CHECK(call_int(*host, *sid, "Arrest") == 2);
    run(sim, 20);
    CHECK(call_int(*host, *sid, "Arrested") == 1);
    sim.execute(cmd::MoveTo{cop, {-700, 300, 0}});
    run(sim, 20);
    CHECK(distance_xy(sim.world().position(sim.world().slot(crook)), sim.world().position(sim.world().slot(cop))) < 100);

    CHECK(call_int(*host, *sid, "Release") == 1);
    run(sim, 1);
    CHECK(call_int(*host, *sid, "Released") == 1);

    CHECK(call_int(*host, *sid, "Link") == 1);
    run(sim, 20);
    CHECK(call_int(*host, *sid, "Linked") == 1);
    CHECK(call_int(*host, *sid, "Release") == 1);
    run(sim, 1);
    CHECK(call_int(*host, *sid, "Released") == 1);

    CHECK(call_int(*host, *sid, "Hurt") == 1);
}

namespace {

const char* kOEScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int Prepare()
{
    GameObject *crook = Find("crook");
    if (OEPolice::GetArrestResistance(crook) != 0.0f) return -1;
    OEPolice::SetArrestResistance(crook, 0.25f, OEPolice::RESIST_SHOVE | OEPolice::RESIST_FLEE);
    if (OEPolice::GetArrestResistance(crook) != 0.25f) return -2;
    OEPolice::SetArrestOutcome(crook, OEPolice::ARREST_SHOVE);
    if (OEPolice::IsBeingArrested(crook)) return -3;
    if (OEPolice::GetStruggle(crook) != OEPolice::STRUGGLE_NONE) return -4;
    GameObject *cop = Find("cop");
    cop->PushActionArrest(ACTION_NEWLIST, crook, true);
    if (!OEPolice::IsBeingArrested(crook)) return -5;
    if (OEPolice::GetArrestingOfficer(crook)->GetID() != cop->GetID()) return -6;
    return 1;
}

int Shoved()
{
    GameObject *crook = Find("crook");
    if (OEPolice::IsBeingArrested(crook)) return -1;
    if (Find("cop")->GetNumActions() != 0) return -2;
    return 1;
}

int Surrender()
{
    GameObject *crook = Find("crook");
    OEPolice::GiveUp(crook, 5.0f);
    if (!OEPolice::HasGivenUp(crook)) return -1;
    if (OEPolice::GetStruggle(crook) != OEPolice::STRUGGLE_GAVEUP) return -2;
    OEPolice::GiveUp(crook, 0.0f);
    if (OEPolice::HasGivenUp(crook)) return -3;
    OEPolice::GiveUp(crook, 5.0f);
    Find("cop")->PushActionArrest(ACTION_NEWLIST, crook, false);
    return 1;
}

int Held()
{
    GameObject *crook = Find("crook");
    if (OEPolice::GetStruggle(crook) != OEPolice::STRUGGLE_LED) return -1;
    if (OEPolice::GetStruggle(Find("cop")) != OEPolice::STRUGGLE_LEADING) return -2;
    if (OEPolice::HasGivenUp(crook)) return -3;
    return 1;
}
)";

} // namespace

TEST_CASE("script: OEPolice arrest resistance, giving up and the struggle") {
    SimSetup setup;
    model::UnitPrototype p;
    p.person = model::PersonPrototype{};
    setup.units["p.e4p"] = p;
    Simulation sim(setup);
    spawn(sim, "cop", {0, 0, 0}, PlayerId{1});
    spawn(sim, "crook", {300, 0, 0}, kNoPlayer);

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto host = std::move(*host_res);
    host->set_simulation(&sim);
    auto sid = host->load_source("Scripts/Game/Command/oe_arrest_test.script", kOEScript);
    REQUIRE(sid);

    CHECK(call_int(*host, *sid, "Prepare") == 1);
    run(sim, 8); // shoved off (OEPolice::ARREST_SHOVE)
    CHECK(call_int(*host, *sid, "Shoved") == 1);
    CHECK(call_int(*host, *sid, "Surrender") == 1);
    run(sim, 8); // gave up: it does not resist
    CHECK(call_int(*host, *sid, "Held") == 1);
}
