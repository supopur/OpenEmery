// Legacy casualty functions against a bound oe::sim::Simulation: scripts injure a person,
// a doctor treats it, a paramedic team lifts, carries and puts it down, scripts kill.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

SimSetup casualty_setup() {
    SimSetup s;
    model::UnitPrototype team;
    team.person = model::PersonPrototype{};
    team.person->role = 2;
    team.person->squad_type = 3;
    team.person->paramedic_team = true;
    s.units["paramedic.e4p"] = team;
    model::UnitPrototype doctor;
    doctor.person = model::PersonPrototype{};
    doctor.person->role = 2;
    doctor.person->squad_type = 3;
    s.units["doctor.e4p"] = doctor;
    model::UnitPrototype dog;
    dog.person = model::PersonPrototype{};
    dog.person->role = 2;
    dog.person->rescue_dog = true;
    s.units["rescuedog.e4p"] = dog;
    return s;
}

ObjectId spawn(Simulation& sim, const char* proto, const char* name, Vec3 at, PlayerId owner) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, proto, name, at, 0, owner});
    return id;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

bool run_until_idle(Simulation& sim, ObjectId id, float seconds) {
    const auto ticks = static_cast<int>(seconds / sim.dt());
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        const Mover* m = sim.world().mover(id);
        if (!m || m->actions.empty()) {
            return true;
        }
    }
    return false;
}

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

// Written for this test, in the style of the base game's Heal, Lift and UnloadPerson.
const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int Before()
{
    Person v(Find("victim"));
    Person d(Find("doctor"));
    Person t(Find("team"));
    Person dog(Find("dog"));
    if (v.IsInjured() || v.IsDead() || v.IsCarried()) return -1;
    if (v.GetHealth() != 1000.0f || v.GetMaxHealth() != 1000.0f) return -2;
    if (v.GetLife() != 1000.0f || v.GetMaxLife() != 1000.0f) return -3;
    if (v.GetInjuredLifeDrain() != 2.0f || v.GetMedicalLifeGain() != 10.0f) return -4;
    if (v.GetRole() != ROLE_CIVILIAN || d.GetRole() != ROLE_SQUAD) return -5;
    if (!t.IsParamedicTeam() || d.IsParamedicTeam()) return -6;
    if (!dog.IsRescueDog() || d.IsRescueDog()) return -7;
    if (Game::ExistsInjuredPerson()) return -8;
    if (!Game::ExistsNonInjuredPerson()) return -9;
    if (v.IsHealing() || v.IsClassified()) return -10;
    if (v.CanBeAsked() || d.CanBeAsked() || dog.CanBeAsked()) return -11;
    return 1;
}

int Hurt()
{
    Person v(Find("victim"));
    v.Hurt(INJUREREASON_SHOT, 300.0f);
    if (v.IsInjured() || v.GetHealth() != 700.0f) return -1;
    if (v.Heal(-5.0f) || !v.Heal(20.0f) || v.GetHealth() != 720.0f) return -8;
    v.Injure(INJUREREASON_SHOT);
    if (!v.IsInjured() || v.IsDead()) return -2;
    if (v.GetInjuryReason() != INJUREREASON_SHOT) return -3;
    if (v.GetHealth() != 0.0f || v.CanBeAsked()) return -4;
    v.SetLife(391.0f);
    if (!v.Heal(0.9f * v.GetMedicalLifeGain()) || v.GetHealth() != 0.0f) return -9;
    v.SetInjuredLifeDrain(5.0f);
    v.SetMedicalLifeGain(50.0f);
    if (v.GetLife() != 400.0f || v.GetInjuredLifeDrain() != 5.0f) return -5;
    if (!Game::ExistsInjuredPerson()) return -6;
    if (Game::GetNumInjuredPersonNotOnTransport() != 1) return -7;
    return 1;
}

int Treat()
{
    GameObject *d = Find("doctor");
    Actor *v = Find("victim");
    d->PushActionMove(ACTION_NEWLIST, v, TARGET_TREATMENT);
    d->PushActionTurnTo(ACTION_APPEND, v);
    d->PushActionHeal(ACTION_APPEND, v);
    return d->GetNumActions();
}

int Treating()
{
    Person v(Find("victim"));
    GameObject *d = Find("doctor");
    if (!v.IsHealing() || !v.IsBeingHealed()) return -1;
    if (!d->IsCurrentAction("EActionTreatPerson")) return -2;
    if (!v.IsClassified()) return -3;
    return 1;
}

int Treated()
{
    Person v(Find("victim"));
    if (v.IsHealing()) return -1;
    if (v.GetLife() < v.GetMaxLife()) return -2;
    if (!v.IsInjured()) return -3; // still lying: transport is next
    return 1;
}

int Lift()
{
    GameObject *t = Find("team");
    Actor *v = Find("victim");
    t->PushActionMove(ACTION_NEWLIST, v, TARGET_TOUCHPERSON);
    t->PushActionTurnTo(ACTION_APPEND, v);
    t->PushActionLift(ACTION_APPEND, v);
    return 1;
}

int Carrying()
{
    Person t(Find("team"));
    Person v(Find("victim"));
    if (!t.IsCarryingPerson() || !t.IsCarryingAnything()) return -1;
    Person carried = t.GetCarried();
    if (carried.GetID() != v.GetID()) return -2;
    if (!v.IsCarried() || !Find("victim")->IsCarried()) return -3;
    if (!Game::ExistsInjuredPerson()) return -4; // being carried still counts
    if (Mission::GetCounter("Injured Persons") != 1) return -6;
    if (t.IsCarryingContaminatedPerson()) return -5;
    return 1;
}

int Unload()
{
    GameObject *t = Find("team");
    t->PushActionUnloadPerson(ACTION_NEWLIST);
    return 1;
}

int Down()
{
    Person t(Find("team"));
    Person v(Find("victim"));
    if (t.IsCarryingPerson() || v.IsCarried()) return -1;
    if (t.GetCarried().IsValid()) return -2;
    if (!Game::ExistsInjuredPerson()) return -3;
    return 1;
}

int Drown()
{
    Person b(Find("bystander"));
    if (Game::ExistsDrowningPerson()) return -1;
    b.SetRole(ROLE_DROWNING);
    if (!b.IsDrowning() || !b.IsInjured() || !Game::ExistsDrowningPerson()) return -2;
    if (b.GetState() != PERSONSTATE_INJURED) return -6;
    b.SetRole(ROLE_CIVILIAN);
    b.Contaminate(CONTAMINATION_CHEMICAL);
    if (!b.IsContaminated() || !b.IsContaminated(CONTAMINATION_CHEMICAL)) return -3;
    if (b.IsContaminated(CONTAMINATION_ATOMIC)) return -4;
    b.Decontaminate(CONTAMINATION_CHEMICAL);
    if (b.IsContaminated()) return -5;
    return 1;
}

int FinishTreatment()
{
    Person v(Find("victim"));
    v.SetLife(990.0f);
    if (!v.Heal(0.0f) || v.Heal(20.0f) || v.GetLife() != 1000.0f || v.Heal(1.0f)) return -3;
    return 1;
}

int StartExposure()
{
    GameObject *source = Find("victim");
    if (source->HasBlockedPerson()) return -1;
    source->SetContaminationArea(CONTAMINATION_ATOMIC, 100.0f);
    source->CheckContamination(CONTAMINATION_CHEMICAL, 100.0f);
    Person b(Find("bystander"));
    if (!b.IsContaminated(CONTAMINATION_CHEMICAL) || b.IsContaminated(CONTAMINATION_ATOMIC)) return -2;
    b.Decontaminate(CONTAMINATION_CHEMICAL);
    return 1;
}

int StopExposure()
{
    Find("victim")->RemoveContaminationArea();
    Person b(Find("bystander"));
    if (!b.IsContaminated(CONTAMINATION_ATOMIC)) return -1;
    Find("victim")->CheckContamination(CONTAMINATION_CHEMICAL, 100.0f);
    b.Decontaminate(CONTAMINATION_ATOMIC);
    Person source(Find("victim"));
    source.Decontaminate(CONTAMINATION_ATOMIC);
    return 1;
}

int DeadPatient()
{
    Person v(Find("victim"));
    v.Kill(INJUREREASON_FIRE);
    if (v.Heal(100.0f)) return -4;
    if (!v.IsDead() || !v.IsInjured()) return -1;
    if (v.GetLife() != 0.0f) return -2;
    return 1;
}
)";

} // namespace

TEST_CASE("script: casualties are injured, treated, lifted, carried and put down") {
    Simulation sim(casualty_setup());
    const ObjectId victim = spawn(sim, "civil.e4p", "victim", {0, 0, 0}, kNoPlayer);
    const ObjectId doctor = spawn(sim, "doctor.e4p", "doctor", {600, 0, 0}, PlayerId{1});
    const ObjectId team = spawn(sim, "paramedic.e4p", "team", {-600, 0, 0}, PlayerId{1});
    spawn(sim, "rescuedog.e4p", "dog", {0, 800, 0}, PlayerId{1});
    spawn(sim, "civil.e4p", "bystander", {0, -800, 0}, kNoPlayer);

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto host = std::move(*host_res);
    host->set_simulation(&sim);
    auto sid = host->load_source("Scripts/Game/Command/casualty_test.script", kScript);
    REQUIRE(sid);

    CHECK(call_int(*host, *sid, "Before") == 1);
    CHECK(call_int(*host, *sid, "Hurt") == 1);

    // The doctor walks up and treats: 50 life a second from 400 to 1000.
    CHECK(call_int(*host, *sid, "Treat") == 3);
    for (int i = 0; i < 20 * 7; ++i) {
        sim.tick();
    }
    CHECK(call_int(*host, *sid, "Treating") == 1);
    CHECK(distance_xy(pos(sim, doctor), pos(sim, victim)) < 200);
    for (int i = 0; i < 20 * 30 && !sim.persons().find(victim)->stable; ++i) {
        sim.tick();
    }
    sim.execute(cmd::ClearActions{doctor}); // it would stay with the patient
    sim.tick();
    sim.tick();
    CHECK(call_int(*host, *sid, "Treated") == 1);

    // The paramedics lift and carry it.
    CHECK(call_int(*host, *sid, "Lift") == 1);
    REQUIRE(run_until_idle(sim, team, 30));
    CHECK(call_int(*host, *sid, "Carrying") == 1);
    sim.execute(cmd::MoveTo{team, {-1000, -1000, 0}});
    REQUIRE(run_until_idle(sim, team, 30));
    CHECK(distance_xy(pos(sim, victim), {-1000, -1000, 0}) < 5);

    // And put it down.
    CHECK(call_int(*host, *sid, "Unload") == 1);
    REQUIRE(run_until_idle(sim, team, 5));
    CHECK(call_int(*host, *sid, "Down") == 1);

    CHECK(call_int(*host, *sid, "Drown") == 1);
    CHECK(call_int(*host, *sid, "FinishTreatment") == 1);
    sim.tick();
    REQUIRE(sim.persons().find(victim));
    CHECK(sim.persons().find(victim)->stable);
    CHECK(sim.persons().find(victim)->life == 1000.0f);
    CHECK(call_int(*host, *sid, "DeadPatient") == 1);
}

TEST_CASE("script: one-time exposure leaves the persistent contamination area in place") {
    Simulation sim(casualty_setup());
    spawn(sim, "civil.e4p", "victim", {}, kNoPlayer);
    const auto other = spawn(sim, "civil.e4p", "bystander", {50, 0, 0}, kNoPlayer);
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("Scripts/Game/Command/exposure.script", kScript);
    REQUIRE(sid);
    CHECK(call_int(**host, *sid, "StartExposure") == 1);
    sim.tick();
    CHECK(call_int(**host, *sid, "StopExposure") == 1);
    sim.tick();
    REQUIRE(sim.persons().find(other));
    CHECK(sim.persons().find(other)->contamination == kContamChemical);
}

TEST_CASE("script: freeplay animal becomes pickable after injury callback and death") {
    SimSetup setup;
    setup.freeplay = true;
    setup.units["cow"].person.emplace().role = static_cast<int>(PersonRole::Animal);
    Simulation sim(setup);
    const auto cow = spawn(sim, "cow", "cow", {}, kNoPlayer);
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    const auto sid = (*host)->load_source("animal.script", R"(
int notifications = 0;
object AnimalMission : MissionScript
{
    void OnPersonInjured(Person *p)
    {
        if (p->GetRole() == ROLE_ANIMAL && p->IsInjured() && !p->IsDead())
        {
            notifications = notifications * 10 + 1;
            p->SetFlag(OF_PULLABLE);
        }
    }

    void OnPersonKilled(Person *p)
    {
        if (p->IsInjured() && p->IsDead() && !p->IsComatose() &&
            p->GetLife() == -30.0f && p->GetHealth() == 0.0f)
            notifications = notifications * 10 + 2;
    }
};
int Strike()
{
    GameObjectList herd = Game::GetGameObjects("cow");
    Person cow(herd.GetObject(0));
    cow.Injure(INJUREREASON_ENERGY);
    return cow.IsInjured() && !cow.IsDead() && cow.GetLife() == 1000.0f &&
           !Game::ExistsInjuredPerson();
}
int Notifications() { return notifications; }
int Pickable() { return Game::ExistsPickableAnimal(); }
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call_int(**host, *sid, "Strike") == 1);
    sim.tick();
    CHECK(call_int(**host, *sid, "Notifications") == 1);
    CHECK((sim.object_flags(cow) & 32u) != 0);
    for (int i = 1; i < 20; ++i) sim.tick();
    CHECK(call_int(**host, *sid, "Pickable") == 0);
    sim.tick();
    CHECK(call_int(**host, *sid, "Notifications") == 12);
    CHECK(call_int(**host, *sid, "Pickable") == 1);
    CHECK(sim.mission_counter("Animal deaths") == 1);
    CHECK(sim.mission_counter("Person deaths") == 0);
    CHECK(sim.mission_counter("Dead Animals") == 1);
    CHECK(sim.mission_counter("Dead Persons") == 0);
    CHECK(sim.mission_counter("PickableAnimal") == 1);
    sim.execute(cmd::SetObjectFlags{cow, 0});
    CHECK(call_int(**host, *sid, "Pickable") == 1);
    sim.tick();
    CHECK(call_int(**host, *sid, "Pickable") == 0);
    sim.execute(cmd::SetHidden{cow, true});
    sim.execute(cmd::SetObjectFlags{cow, 32});
    sim.tick();
    CHECK(call_int(**host, *sid, "Pickable") == 1);
    CHECK(call_int(**host, *sid, "Notifications") == 12);
}
