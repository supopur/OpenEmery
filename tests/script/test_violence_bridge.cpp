// Legacy violence functions against a bound oe::sim::Simulation: command scripts written for this
// test (in the style of the base game's Shoot, DrawWeapon, Aim and the missions' gangsters) shoot,
// fight, throw and aim; settings land in the combat state (docs/sim.md, "Violence").
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

model::FireMaterial wood() {
    model::FireMaterial m;
    m.name = "Wood";
    m.ignition_heat = 2000;
    m.heat_output = 1500;
    m.burn_time = 120;
    m.growth_time = 20;
    m.cooling = 100;
    return m;
}

const model::FireMaterials& materials() {
    static const model::FireMaterials m{{wood()}};
    return m;
}

SimSetup setup() {
    SimSetup s;
    model::UnitPrototype gangster;
    gangster.person = model::PersonPrototype{};
    gangster.person->role = 3;
    s.units["gangster.e4p"] = gangster;
    s.vehicle_sizes["car.e4p"] = {600, 120};
    s.fire.materials = &materials();
    s.fire.prototypes["crate.e4p"].material = "Wood";
    s.combat = CombatRules::legacy(); // scripts see exact numbers
    s.gangsters.shot_panic_range = 0; // the victim stands still for the counts below
    s.combat.aim_time = 0.6f;
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, kNoPlayer});
    return id;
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

float health(const Simulation& sim, ObjectId id) {
    const PersonState* p = sim.persons().find(id);
    REQUIRE(p);
    return p->health;
}

const char* kScript = R"(
object TShoot : CommandScript
{
    TShoot() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Caller->PushActionTurnTo(ACTION_NEWLIST, Target);
        Caller->PushActionShoot(ACTION_APPEND, Target);
    }
};
object TShootId : CommandScript
{
    TShootId() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Caller->PushActionShoot(ACTION_NEWLIST, Target->GetID());
    }
};
object TFist : CommandScript
{
    TFist() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Caller->PushActionFistFight(ACTION_NEWLIST, Target, true);
    }
};
object TMolotov : CommandScript
{
    TMolotov() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Caller->PushActionThrowMolotov(ACTION_NEWLIST, Target->GetPosition(), 5000.f);
    }
};
object TStone : CommandScript
{
    TStone() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Caller->PushActionThrowStone(ACTION_NEWLIST, Target->GetPosition(), 10.f);
    }
};
object TDraw : CommandScript
{
    TDraw() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID) { Caller->PushActionEquipWeapon(ACTION_NEWLIST, true); }
};
object THolster : CommandScript
{
    THolster() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID) { Caller->PushActionEquipWeapon(ACTION_NEWLIST, false); }
};
object TAim : CommandScript
{
    TAim() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID) { Caller->PushActionPrepareAim(ACTION_NEWLIST); }
};
object TAimEnd : CommandScript
{
    TAimEnd() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID) { Caller->PushActionAimEnd(ACTION_NEWLIST); }
};
object TThrow : CommandScript
{
    TThrow() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Vector pos = Target->GetPosition();
        Person p(Caller);
        if (p.GetThrowPosition(pos))
            Caller->PushActionMove(ACTION_NEWLIST, pos);
        Caller->PushActionThrow(ACTION_APPEND, Target->GetPosition());
    }
};

GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int Settings()
{
    Person p(Find("gangster"));
    p.SetShootRange(10.f);
    p.SetShootPower(100.f);
    p.SetShootFrequency(2000.75f);
    Person other(Find("victim"));
    other.SetShootPower(20.f);
    p.SetStoneThrowLifeDuration(10.f);
    p.SetShootAtPsychologist(true);
    p.SetPrimaryTarget(Find("victim"));
    p.EnableAutoTarget(false);
    return 1;
}

int AimId()
{
    Person p(Find("gangster"));
    return p.GetAimTargetID();
}

int Aiming()
{
    return Find("gangster")->IsAiming() ? 1 : 0;
}

int Car()
{
    Vehicle fake(Find("victim"));
    if (fake.AddRifleToGetawayCar()) return -7;
    Vehicle v(Find("car"));
    if (v.GetAutoShoot()) return -1;
    if (!v.AddRifleToGetawayCar()) return -2;
    if (v.AddRifleToGetawayCar()) return -3;
    if (v.GetAutoShoot()) return -4;
    v.SetAutoShoot(true);
    if (!v.GetAutoShoot()) return -6;
    v.SetAutoShoot(false);
    if (v.GetAutoShoot()) return -5;
    v.EnableAutoTarget(false);
    return 1;
}

int ThrowPos()
{
    Person p(Find("gangster"));
    Vector far(5000.f, 0.f, 0.f);
    if (!p.GetThrowPosition(far)) return -1;
    if (far.x > 3300.f || far.x < 3000.f) return -2;
    Vector near(500.f, 0.f, 0.f);
    if (p.GetThrowPosition(near)) return -3;
    float x = 5000.f, y = 0.f, z = 0.f;
    if (!p.GetThrowPosition(x, y, z)) return -4;
    if (x > 3300.f) return -5;
    return 1;
}
)";

void order(LegacyScriptHost& host, ScriptId sid, const char* command, ObjectId caller, ObjectId target) {
    const std::vector<Value> a{game_object_ref(caller), game_object_ref(target), std::int64_t{0}};
    REQUIRE_MESSAGE(host.call_method(sid, command, "PushActions", a), command);
}

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: gangsters shoot, fight, throw and aim through the legacy API") {
    Simulation sim(setup());
    const ObjectId g = spawn(sim, ObjectKind::Person, "gangster.e4p", "gangster", {0, 0, 0});
    const ObjectId victim = spawn(sim, ObjectKind::Person, "", "victim", {450, 0, 0});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", "car", {0, 3000, 0});
    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", "crate", {600, 300, 0});
    const ObjectId far_crate = spawn(sim, ObjectKind::Object, "crate.e4p", "far_crate", {1800, 300, 0});
    (void)car;

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/Command/violence_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    // Settings reach the combat state, in world units and seconds.
    CHECK(call_int(host, sid, "Settings") == 1);
    const CombatState& cs = sim.world().combat(g);
    CHECK(sim.world().combat(victim).power == CombatState{}.power);
    CHECK(cs.range == doctest::Approx(500)); // 10 m
    CHECK(cs.power == doctest::Approx(100));
    CHECK(cs.interval == doctest::Approx(2.0f)); // 2000 ms
    CHECK(cs.stone_life == doctest::Approx(10));
    CHECK(cs.shoot_at_psychologist);
    CHECK(cs.primary_target == victim);
    CHECK_FALSE(cs.auto_target);

    // Shooting: instant and exact in the legacy mode; the weapon is drawn by shooting.
    CHECK(call_int(host, sid, "AimId") == -1);
    order(host, sid, "TShoot", g, victim);
    for (int i = 0; i < 10 && !sim.aim_target(g); ++i) {
        sim.tick();
    }
    CHECK(call_int(host, sid, "AimId") == static_cast<std::int64_t>(victim.value));
    REQUIRE(run_until_idle(sim, g, 5));
    CHECK(health(sim, victim) == doctest::Approx(900));
    CHECK(sim.equipment(g) == model::kEquipPistol);
    for (int i = 0; i < 5; ++i) {
        sim.tick();
    }
    CHECK(call_int(host, sid, "AimId") == -1);

    // By the object's number.
    order(host, sid, "TShootId", g, victim);
    REQUIRE(run_until_idle(sim, g, 6));
    CHECK(health(sim, victim) == doctest::Approx(800));

    // Holster and draw.
    order(host, sid, "THolster", g, victim);
    REQUIRE(run_until_idle(sim, g, 1));
    CHECK(sim.equipment(g) == 0);
    order(host, sid, "TDraw", g, victim);
    REQUIRE(run_until_idle(sim, g, 1));
    CHECK(sim.equipment(g) == model::kEquipPistol);

    // A rifleman takes aim and lowers the rifle.
    sim.execute(cmd::SetEquipment{g, model::kEquipRifle});
    CHECK(call_int(host, sid, "Aiming") == 0);
    order(host, sid, "TAim", g, g);
    REQUIRE(run_until_idle(sim, g, 3));
    CHECK(call_int(host, sid, "Aiming") == 1);
    order(host, sid, "TAimEnd", g, g);
    REQUIRE(run_until_idle(sim, g, 1));
    CHECK(call_int(host, sid, "Aiming") == 0);
    sim.execute(cmd::SetEquipment{g, 0});

    // Fists: until the victim is down.
    sim.execute(cmd::SetPersonValue{victim, PersonValue::Health, 50});
    order(host, sid, "TFist", g, victim);
    REQUIRE(run_until_idle(sim, g, 20));
    CHECK(sim.persons().find(victim)->injured);

    // A stone and a molotov.
    const ObjectId bystander = spawn(sim, ObjectKind::Person, "", "bystander", {600, 300, 0});
    order(host, sid, "TStone", g, bystander);
    REQUIRE(run_until_idle(sim, g, 10));
    CHECK(health(sim, bystander) == doctest::Approx(990));
    order(host, sid, "TMolotov", g, crate);
    REQUIRE(run_until_idle(sim, g, 10));
    for (int i = 0; i < 20; ++i) {
        sim.tick();
    }
    CHECK(sim.fire().is_burning(crate));
    CHECK_FALSE(sim.fire().is_burning(far_crate));

    // Getaway car and the throw position.
    CHECK(call_int(host, sid, "Car") == 1);
    CHECK(call_int(host, sid, "ThrowPos") == 1);
    const ObjectId flash_target = spawn(sim, ObjectKind::Object, "crate.e4p", "flash", {5000, 0, 0});
    sim.execute(cmd::SetEquipment{g, model::kEquipFlashGrenade});
    order(host, sid, "TThrow", g, flash_target);
    REQUIRE(run_until_idle(sim, g, 60));
    CHECK(sim.equipment(g) == 0); // thrown
    CHECK(distance_xy(sim.world().position(sim.world().slot(g)), {5000, 0, 0}) <= sim.combat_rules().throw_range);
}

TEST_CASE("script: OEPolice vests and bleeding") {
    Simulation sim(setup());
    const ObjectId cop = spawn(sim, ObjectKind::Person, "", "cop", {0, 0, 0});
    const char* source = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int Vest()
{
    Person p(Find("cop"));
    if (OEPolice::GetVest(&p) != 0.f) return -1;
    OEPolice::SetVest(&p, 0.8f);
    if (OEPolice::GetVest(&p) < 0.79f || OEPolice::GetVest(&p) > 0.81f) return -2;
    OEPolice::SetVest(&p, 7.f);
    if (OEPolice::GetVest(&p) != 1.f) return -3;
    OEPolice::SetVest(&p, 0.f);
    if (OEPolice::GetVest(&p) != 0.f) return -4;
    return 1;
}

int Bleeding()
{
    Person p(Find("cop"));
    if (OEPolice::GetBleeding(&p) != 0.f) return -1;
    OEPolice::SetBleeding(&p, 5.f);
    if (OEPolice::GetBleeding(&p) != 5.f) return -2;
    OEPolice::SetBleeding(&p, -3.f);
    if (OEPolice::GetBleeding(&p) != 0.f) return -3;
    OEPolice::SetBleeding(&p, 2.f);
    return 1;
}
)";
    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/oepolice_test.script", source);
    REQUIRE(sid_res);
    CHECK(call_int(host, *sid_res, "Vest") == 1);
    CHECK(call_int(host, *sid_res, "Bleeding") == 1);
    CHECK(sim.persons().find(cop)->bleeding == doctest::Approx(2));
    const float before = health(sim, cop);
    for (int i = 0; i < 20; ++i) {
        sim.tick();
    }
    CHECK(health(sim, cop) == doctest::Approx(before - 2).epsilon(0.01)); // a second of bleeding
}
