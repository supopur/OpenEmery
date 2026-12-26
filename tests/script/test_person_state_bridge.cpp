// Person state setters, carrying notes, equipment location, rescue dogs and object-flag
// queries of the legacy API against a bound oe::sim::Simulation (Stage S4).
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

SimSetup person_setup() {
    SimSetup s;
    model::UnitPrototype team;
    team.person = model::PersonPrototype{};
    team.person->role = 2;
    s.units["medic.e4p"] = team;
    model::UnitPrototype dog;
    dog.person = model::PersonPrototype{};
    dog.person->role = 2;
    dog.person->rescue_dog = true;
    s.units["rescuedog.e4p"] = dog;
    model::UnitPrototype dekon;
    dekon.type = 5; // VT_FIREFIGHTERS_DEKONP
    dekon.passengers = 2;
    dekon.transports = 2;
    s.units["dekonp.e4p"] = dekon;
    s.vehicle_sizes["dekonp.e4p"] = {600, 120};
    model::UnitPrototype crate;
    crate.object_flags = 1u << 5;
    s.units["crate.e4p"] = crate;
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, PlayerId{1}});
    return id;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int Values()
{
    Person p(Find("medic2"));
    p.SetHealth(1250.f);
    p.SetLife(-10.f);
    p.SetMaxHealth(0.f);
    p.SetMaxLife(-10.f);
    if (p.GetHealth() != 1250.f || p.GetLife() != -10.f) return -1;
    if (p.GetMaxHealth() != 0.f || p.GetMaxLife() != -10.f) return -2;
    p.SetMedicalLifeGain(-10.f);
    p.SetInjuredLifeDrain(-10.f);
    if (p.GetMedicalLifeGain() != 0.f || p.GetInjuredLifeDrain() != 0.f) return -3;
    return 1;
}

int Setters()
{
    Person p(Find("medic"));
    if (p.GetResistance(INJUREREASON_FIRE) != 0.0f) return -1;
    if (!p.SetResistance(INJUREREASON_FIRE, 0.5f)) return -2;
    if (p.GetResistance(INJUREREASON_FIRE) != 0.5f) return -3;
    p.SetUpgradeLevel(3);
    p.SetAutoHealDistance(400.0f);
    p.SetBloodPuddle(true);
    p.ClearReceivedEnergies();
    if (p.IsComatose()) return -4;
    p.Injure(INJUREREASON_SHOT);
    if (p.IsComatose()) return -5;
    p.SetLife(100.0f);
    if (p.IsComatose()) return -6;
    p.SetLife(0.0f); // life ran out: not dead yet, a doctor can still revive it
    if (p.IsDead() || p.IsComatose() || p.GetState() != PERSONSTATE_INJURED) return -7;
    if (p.IsInDLKBasket() || Game::IsCivilianInTrigger("t")) return -8;
    return 1;
}

int CheckComa()
{
    Person p(Find("medic"));
    if (!p.IsComatose() || p.GetState() != PERSONSTATE_COMATOSE) return -1;
    p.SetLife(0.f);
    if (!p.Heal(2.f) || !p.IsComatose()) return -2;
    if (!p.Heal(1.f) || p.GetState() != PERSONSTATE_INJURED) return -3;
    return 1;
}

int Flags()
{
    if (Game::ExistsObjectWithFlagSet(OF_USABLE)) return -1;
    if (Game::GetNrObjectsWithFlagSet(OF_COOLABLE) != 0) return -2;
    GameObject *c = Find("crate");
    c->SetFlag(OF_USABLE);
    if (!Game::ExistsObjectWithFlagSet(OF_USABLE) || !Game::ExistsNormalObjectWithFlagSet(OF_USABLE)) return -3;
    c->SetFlag(OF_COOLABLE);
    GameObject *c2 = Find("crate2");
    c2->SetFlag(OF_COOLABLE);
    if (Game::GetNrObjectsWithFlagSet(OF_COOLABLE) != 2) return -4;
    c2->Hide();
    if (Game::GetNrObjectsWithFlagSet(OF_COOLABLE) != 2) return -5;
    if (Game::ExistsNormalObjectWithFlagSet(OF_COOLABLE) == false) return -6;
    c->Hide();
    if (!Game::ExistsNormalObjectWithFlagSet(OF_COOLABLE)) return -7;
    if (Game::ExistsNormalObjectWithFlagSet(OF_USABLE)) return -8;
    if (!Game::ExistsObjectWithFlagSet(OF_USABLE)) return -9;
    if (Game::GetNrObjectsWithFlagSet(OF_COOLABLE | OF_USABLE) != 2) return -10;
    if (Game::ExistsObjectWithFlagSet(OF_COOLABLE | OF_USABLE)) return -11;
    Mission::SetCounter("Usable Objects", 0);
    if (Game::ExistsObjectWithFlagSet(OF_USABLE)) return -12;
    if (Game::GetNrObjectsWithFlagSet(OF_USABLE) != 1) return -13;
    return 1;
}

int Equip()
{
    Person p(Find("medic"));
    GameObject *c = Find("crate");
    if (!p.SetObjectToEquipmentLocation(*c)) return -1;
    if (p.SetObjectToEquipmentLocation(*Find("medic2"))) return -2;
    return 1;
}

int Unequip()
{
    Person p(Find("medic"));
    if (!p.SetObjectToEquipmentLocation(*Find("crate"), false)) return -1;
    return 1;
}

int Dekon()
{
    Person p(Find("medic"));
    return p.CanEnterDekonP() ? 1 : 0;
}

int EnterDekon()
{
    Person p(Find("medic"));
    p.AssignCommand("AttachFireHose");
    if (p.CanEnterDekonP()) return -1;
    p.SetResistance(INJUREREASON_CONTAM_CHEM, 1.0f);
    p.ExposeContamination(CONTAMINATION_CHEMICAL);
    if (p.IsContaminated()) return -2;
    p.Contaminate(CONTAMINATION_CHEMICAL);
    if (!p.CanEnterDekonP()) return -3;
    Vehicle v(Find("dekon"));
    if (v.IsDecontaminating()) return -4;
    p.PushActionEnterCar(ACTION_NEWLIST, &v);
    return 1;
}

int DekonRunning()
{
    Vehicle v(Find("dekon"));
    return v.IsDecontaminating() ? 1 : 0;
}

int CarryOn()
{
    Person v(Find("medic2"));
    GameObject *c = Find("medic");
    v.Carried(true, false, c);
    return v.IsCarried() ? 1 : 0;
}

int CarryOff()
{
    Person v(Find("medic2"));
    v.Carried(false, false, Find("medic"));
    return v.IsCarried() ? 1 : 0;
}

int CallDog()
{
    Person p(Find("medic"));
    if (!Game::ExistsFreeRescueDog()) return -1;
    p.PushActionCallDog(ACTION_NEWLIST, Find("medic"));
    return 1;
}

int Search()
{
    Person p(Find("medic"));
    Person d = p.GetArrested();
    if (!p.IsLinkedWithPerson() || !d.IsValid() || !d.IsRescueDog() || d.IsArrested()) return -1;
    p.PushActionRelease(ACTION_NEWLIST);
    d.PushActionDogSearch(ACTION_NEWLIST);
    d.PushActionDogDig(ACTION_APPEND, 2.0f);
    return 1;
}

int NoDog() { return Game::ExistsFreeRescueDog() ? 1 : 0; }
)";

} // namespace

TEST_CASE("script: person state setters, flag counts and equipment location") {
    Simulation sim(person_setup());
    const ObjectId medic = spawn(sim, ObjectKind::Person, "medic.e4p", "medic", {0, 0, 0});
    spawn(sim, ObjectKind::Person, "medic.e4p", "medic2", {200, 0, 0});
    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", "crate", {1000, 0, 0});
    spawn(sim, ObjectKind::Object, "crate.e4p", "crate2", {1500, 0, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto host = std::move(*host_res);
    host->set_simulation(&sim);
    auto sid = host->load_source("Scripts/Game/Command/person_state_test.script", kScript);
    REQUIRE(sid);

    CHECK(call_int(*host, *sid, "Values") == 1);
    CHECK(call_int(*host, *sid, "Setters") == 1);
    const PersonState* ps = sim.persons().find(medic);
    REQUIRE(ps);
    CHECK(ps->upgrade_level == 3);
    CHECK(ps->auto_heal_distance == 400.0f);
    CHECK(ps->blood_puddle);
    CHECK(ps->resistance[1] == 0.5f);

    sim.tick();
    CHECK(call_int(*host, *sid, "CheckComa") == 1);
    CHECK(call_int(*host, *sid, "Flags") == 1);

    // Attached: the crate follows the medic; put down in front of it.
    CHECK(call_int(*host, *sid, "Equip") == 1); // (default argument: attach)
    sim.execute(cmd::SetPosition{medic, {300, 300, 0}});
    sim.tick();
    CHECK(sim.attached_to(crate) == medic);
    CHECK(distance_xy(pos(sim, crate), pos(sim, medic)) < 1);
    CHECK(call_int(*host, *sid, "Unequip") == 1);
    CHECK(sim.attached_to(crate) == kNoObject);
    CHECK(distance_xy(pos(sim, crate), pos(sim, medic)) < 100);
}

TEST_CASE("script: CanEnterDekonP checks commands and companions independently of the fleet") {
    Simulation sim(person_setup());
    const ObjectId medic = spawn(sim, ObjectKind::Person, "medic.e4p", "medic", {0, 0, 0});
    const ObjectId other = spawn(sim, ObjectKind::Person, "medic.e4p", "medic2", {200, 0, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto host = std::move(*host_res);
    host->set_simulation(&sim);
    auto sid = host->load_source("Scripts/Game/Command/person_state_test2.script", kScript);
    REQUIRE(sid);

    CHECK(call_int(*host, *sid, "Dekon") == 1);
    CHECK(call_int(*host, *sid, "CarryOn") == 1);
    CHECK(sim.persons().find(medic)->carrying == other);
    CHECK(call_int(*host, *sid, "Dekon") == 0);
    sim.execute(cmd::Contaminate{other, cmd::ContaminationKind::Chemical});
    CHECK(call_int(*host, *sid, "Dekon") == 1);
    CHECK(call_int(*host, *sid, "CarryOff") == 0);
    CHECK(!sim.persons().find(medic)->carrying);
    CHECK(!sim.world().mover(medic)->linked);
}

TEST_CASE("script: a rescue dog is called, searches and digs") {
    Simulation sim(person_setup());
    // The dog's search must survive a tick before the handler processes Release.
    const ObjectId dog = spawn(sim, ObjectKind::Person, "rescuedog.e4p", "dog", {1500, 0, 0});
    const ObjectId medic = spawn(sim, ObjectKind::Person, "medic.e4p", "medic", {0, 0, 0});
    const ObjectId victim = spawn(sim, ObjectKind::Person, "medic.e4p", "medic2", {0, 1500, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto host = std::move(*host_res);
    host->set_simulation(&sim);
    auto sid = host->load_source("Scripts/Game/Command/person_state_test3.script", kScript);
    REQUIRE(sid);

    CHECK(call_int(*host, *sid, "CallDog") == 1);
    for (int i = 0; i < 20 * 20 && !sim.world().mover(medic)->linked; ++i) {
        sim.tick();
    }
    CHECK(sim.world().mover(medic)->linked == dog);
    CHECK(distance_xy(pos(sim, dog), pos(sim, medic)) < 300);
    CHECK(call_int(*host, *sid, "NoDog") == 0); // led now

    sim.execute(cmd::MoveTo{medic, {1000, 0, 0}});
    for (int i = 0; i < 20 * 10; ++i) sim.tick();
    CHECK(pos(sim, dog).x > 800);
    CHECK(distance_xy(pos(sim, dog), pos(sim, medic)) < 100);
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(medic));
    REQUIRE(snap.find(dog));
    CHECK((snap.find(medic)->pose.bits & kPoseLeading) == 0);
    CHECK((snap.find(dog)->pose.bits & kPoseLed) == 0);


    sim.execute(cmd::InjurePerson{victim, InjuryReason::Shot});
    CHECK(call_int(*host, *sid, "Search") == 1);
    for (int i = 0; i < 20 * 30; ++i) {
        sim.tick();
    }
    CHECK(distance_xy(pos(sim, dog), pos(sim, victim)) < 300);
    CHECK_FALSE(sim.world().mover(medic)->linked);
    CHECK_FALSE(sim.persons().find(dog)->led_by);
    CHECK(call_int(*host, *sid, "NoDog") == 1);
}

TEST_CASE("script: resistance, forced contamination and a DekonP treatment cycle") {
    Simulation sim(person_setup());
    const auto medic = spawn(sim, ObjectKind::Person, "medic.e4p", "medic", {});
    spawn(sim, ObjectKind::Vehicle, "dekonp.e4p", "dekon", {250, 0, 0});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("Scripts/Game/Command/dekon.script", kScript);
    REQUIRE(sid);
    REQUIRE(call_int(**host, *sid, "EnterDekon") == 1);
    for (int i = 0; i < 100 && !sim.world().mover(medic)->vehicle; ++i) sim.tick();
    REQUIRE(call_int(**host, *sid, "DekonRunning") == 1);
    for (int i = 0; i < 220; ++i) sim.tick();
    CHECK(call_int(**host, *sid, "DekonRunning") == 0);
    CHECK(sim.persons().find(medic)->contamination == 0);
    CHECK_FALSE(sim.world().mover(medic)->vehicle);
}
