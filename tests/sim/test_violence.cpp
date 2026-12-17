// Violence in the simulation: shots (the legacy instant mode and the ballistic default),
// blocking, stray hits, rate of fire, range, per-unit stats, fists, thrown things, aiming, units
// that shoot by themselves (docs/sim.md, "Violence").
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

model::FireMaterial material(const char* name, float ignition, float output) {
    model::FireMaterial m;
    m.name = name;
    m.ignition_heat = ignition;
    m.heat_output = output;
    m.burn_time = 120;
    m.growth_time = 20;
    m.cooling = 100;
    return m;
}

const model::FireMaterials& materials() {
    static const model::FireMaterials m{{material("Wood", 2000, 1500), material("Person", 1, 1)}};
    return m;
}

SimSetup setup() {
    SimSetup s;
    model::UnitPrototype gangster;
    gangster.person = model::PersonPrototype{};
    gangster.person->role = 3;
    s.units["gangster.e4p"] = gangster;
    model::UnitPrototype cop;
    cop.person = model::PersonPrototype{};
    cop.person->role = 2;
    cop.person->squad_type = 11; // PT_POLICEMEN
    cop.type = 11;
    s.units["cop.e4p"] = cop;
    model::UnitPrototype psychologist = cop;
    psychologist.type = 9; // PT_PSYCHOLOGIST
    s.units["psychologist.e4p"] = psychologist;
    model::UnitPrototype sniper = gangster;
    sniper.combat.power = 333;
    sniper.combat.accuracy = 1;
    sniper.combat.interval = 0.5f;
    s.units["sniper.e4p"] = sniper;
    s.vehicle_sizes["car.e4p"] = {600, 120};
    s.fire.materials = &materials();
    s.fire.prototypes["crate.e4p"].material = "Wood";
    s.combat.aim_time = 0; // tests that look at aiming set it
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, Vec3 at, PlayerId owner = kNoPlayer) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, "", at, 0, owner});
    return id;
}

ObjectId person(Simulation& sim, const char* proto, Vec3 at) {
    return spawn(sim, ObjectKind::Person, proto, at, std::string(proto) == "cop.e4p" ? PlayerId{1} : kNoPlayer);
}

float health(const Simulation& sim, ObjectId id) {
    const PersonState* p = sim.persons().find(id);
    REQUIRE(p);
    return p->health;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

// Runs and returns every shot fired.
std::vector<event::ShotFired> run(Simulation& sim, float seconds) {
    std::vector<event::ShotFired> shots;
    const auto ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            if (const auto* s = std::get_if<event::ShotFired>(&e)) {
                shots.push_back(*s);
            }
        }
    }
    return shots;
}

void set_combat(Simulation& sim, ObjectId id, CombatValue what, float value) {
    sim.execute(cmd::SetCombat{id, what, value, kNoObject});
}

void make_sturdy(Simulation& sim, ObjectId id) {
    sim.execute(cmd::SetPersonValue{id, PersonValue::MaxHealth, 1e6f});
    sim.execute(cmd::SetPersonValue{id, PersonValue::Health, 1e6f});
}

} // namespace

TEST_CASE("violence: the legacy mode shoots instantly and always hits, whatever stands between") {
    SimSetup s = setup();
    s.combat.instant_hits = true;
    s.combat.accuracy = 0;
    Simulation sim(s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {1500, 0, 0});
    spawn(sim, ObjectKind::Vehicle, "car.e4p", {700, 0, 0}); // a wall in between: ignored
    sim.execute(cmd::Shoot{a, b});
    const auto shots = run(sim, 1);
    REQUIRE(shots.size() == 1);
    CHECK(shots[0].hit == b);
    CHECK(shots[0].travel == 0);
    CHECK(health(sim, b) == doctest::Approx(900));
    CHECK(sim.equipment(a) == model::kEquipPistol); // shooting draws the weapon
}

TEST_CASE("violence: ballistic shots hit by accuracy, miss by the aim spread") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {1000, 0, 0});
    make_sturdy(sim, b);
    set_combat(sim, a, CombatValue::Interval, 0.1f);
    set_combat(sim, a, CombatValue::Power, 1);
    SUBCASE("perfect aim never misses") {
        set_combat(sim, a, CombatValue::Accuracy, 1);
        for (int i = 0; i < 10; ++i) {
            sim.execute(cmd::Shoot{a, b});
        }
        const auto shots = run(sim, 3);
        REQUIRE(shots.size() == 10);
        for (const auto& sh : shots) {
            CHECK(sh.hit == b);
            CHECK(sh.travel == doctest::Approx(1000.0f / s.combat.bullet_speed).epsilon(0.05));
        }
    }
    SUBCASE("a poor shot misses some") {
        set_combat(sim, a, CombatValue::Accuracy, 0.5f);
        for (int i = 0; i < 40; ++i) {
            sim.execute(cmd::Shoot{a, b});
        }
        const auto shots = run(sim, 8);
        REQUIRE(shots.size() == 40);
        int hits = 0;
        for (const auto& sh : shots) {
            hits += sh.hit == b ? 1 : 0;
        }
        CHECK(hits > 5);
        CHECK(hits < 35);
        CHECK(health(sim, b) == doctest::Approx(1e6f - static_cast<float>(hits)));
    }
}

TEST_CASE("violence: a wall stops the shot, a person in the line takes it") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {1500, 0, 0});
    set_combat(sim, a, CombatValue::Accuracy, 1);
    SUBCASE("a car in between") {
        const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {700, 0, 0});
        sim.execute(cmd::Shoot{a, b});
        const auto shots = run(sim, 1);
        REQUIRE(shots.size() == 1);
        CHECK(shots[0].hit == car);
        CHECK(shots[0].impact.x < 700);
        CHECK(health(sim, b) == doctest::Approx(1000));
    }
    SUBCASE("a bystander in the line") {
        const ObjectId stray = person(sim, "", {600, 5, 0});
        sim.execute(cmd::Shoot{a, b});
        const auto shots = run(sim, 1);
        REQUIRE(shots.size() == 1);
        CHECK(shots[0].hit == stray);
        CHECK(health(sim, stray) < 1000);
        CHECK(health(sim, b) == doctest::Approx(1000));
    }
    SUBCASE("a lying person is passed over") {
        const ObjectId down = person(sim, "", {600, 0, 0});
        sim.execute(cmd::InjurePerson{down, InjuryReason::Unknown});
        sim.execute(cmd::Shoot{a, b});
        const auto shots = run(sim, 1);
        REQUIRE(shots.size() == 1);
        CHECK(shots[0].hit == b);
    }
}

TEST_CASE("violence: the rate of fire, the range and stats of the prototype") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {1000, 0, 0});
    make_sturdy(sim, b);
    SUBCASE("two shots are an interval apart") {
        set_combat(sim, a, CombatValue::Interval, 2);
        sim.execute(cmd::Shoot{a, b});
        sim.execute(cmd::Shoot{a, b, ActionInsert::Append});
        std::vector<float> times;
        for (int i = 0; i < 120; ++i) {
            sim.tick();
            for (const auto& e : sim.events()) {
                if (std::holds_alternative<event::ShotFired>(e)) {
                    times.push_back(static_cast<float>(sim.time()));
                }
            }
        }
        REQUIRE(times.size() == 2);
        CHECK(times[1] - times[0] == doctest::Approx(2.0f).epsilon(0.05));
    }
    SUBCASE("a target out of range: walk up, then shoot") {
        set_combat(sim, a, CombatValue::Range, 400);
        sim.execute(cmd::Shoot{a, b});
        const auto shots = run(sim, 15);
        REQUIRE(shots.size() == 1);
        CHECK(distance_xy(shots[0].origin, pos(sim, b)) <= 400 * 1.06f);
        CHECK(pos(sim, a).x > 500);
    }
    SUBCASE("stats of the prototype") {
        const ObjectId sn = person(sim, "sniper.e4p", {0, 200, 0});
        const Simulation::ShotStats st = sim.shot_stats(sn);
        CHECK(st.power == 333);
        CHECK(st.accuracy == 1);
        CHECK(st.interval == doctest::Approx(0.5f));
        CHECK(st.range == s.combat.range); // not set: the rules'
        set_combat(sim, sn, CombatValue::Power, 7);
        CHECK(sim.shot_stats(sn).power == 7); // a script's value wins
        CHECK(sim.shot_stats(a).power == s.combat.power);
    }
}

TEST_CASE("violence: only the game changes combat values") {
    Simulation sim(setup());
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    sim.submit({PlayerId{3}, cmd::SetCombat{a, CombatValue::Power, 5, kNoObject}});
    sim.tick();
    CHECK(sim.world().combat(a).power == 0);
    bool rejected = false;
    for (const auto& e : sim.events()) {
        rejected = rejected || std::holds_alternative<event::CommandRejected>(e);
    }
    CHECK(rejected);
    set_combat(sim, a, CombatValue::Power, 5);
    CHECK(sim.world().combat(a).power == 5);
}

TEST_CASE("violence: a fist fight goes on until the opponent is down") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {500, 0, 0});
    sim.execute(cmd::SetPersonValue{b, PersonValue::Health, 100});
    sim.execute(cmd::FistFight{a, b, true});
    int hits = 0;
    for (int i = 0; i < 20 * 20; ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            hits += std::holds_alternative<event::FistHit>(e) ? 1 : 0;
        }
    }
    CHECK(sim.persons().find(b)->injured);
    CHECK(hits == 3); // 100 health, 40 a hit
    CHECK(sim.world().mover(a)->actions.empty());
    CHECK(distance_xy(pos(sim, a), pos(sim, b)) < s.combat.fist_reach);
}

TEST_CASE("violence: snapshots count shots, blows and hits for the persons' clips") {
    SimSetup s = setup();
    s.combat.instant_hits = true;
    s.combat.return_fire = false;
    s.combat.aim_time = 0.5f;
    Simulation sim(s);
    const ObjectId a = person(sim, "cop.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "gangster.e4p", {600, 0, 0});
    make_sturdy(sim, b);
    sim.execute(cmd::Shoot{a, b});
    sim.tick();
    sim.tick();
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(a));
    CHECK((snap.find(a)->pose.bits & kPoseAimAt) != 0); // taking aim at its target
    CHECK(snap.find(a)->pose.other == b);
    CHECK(snap.find(a)->pose.shots == 0);
    CHECK((snap.find(b)->pose.bits & kPoseGangster) != 0);
    const auto shots = run(sim, 1);
    REQUIRE(shots.size() == 1);
    sim.write_snapshot(snap);
    CHECK(snap.find(a)->pose.shots == 1);
    CHECK(snap.find(b)->pose.hits == 1);

    const ObjectId c = person(sim, "gangster.e4p", {600, 80, 0});
    make_sturdy(sim, c);
    sim.execute(cmd::FistFight{b, c, false});
    run(sim, 10);
    sim.write_snapshot(snap);
    CHECK(snap.find(b)->pose.blows == s.combat.fist_rounds);
    CHECK(snap.find(c)->pose.hits == s.combat.fist_rounds);
}

TEST_CASE("violence: a short fist fight stops after a few rounds") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {60, 0, 0});
    sim.execute(cmd::FistFight{a, b, false});
    run(sim, 10);
    CHECK(health(sim, b) == doctest::Approx(1000 - 3 * s.combat.fist_power));
    CHECK_FALSE(sim.persons().find(b)->injured);
}

TEST_CASE("violence: stones hurt people where they land, molotovs ignite") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId near = person(sim, "", {500, 0, 0});
    const ObjectId far = person(sim, "", {500, 400, 0});
    sim.execute(cmd::ThrowAction{a, {500, 0, 0}, ThrowKind::Stone, 10, 0});
    bool thrown = false;
    for (int i = 0; i < 60; ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            thrown = thrown || std::holds_alternative<event::ThingThrown>(e);
        }
    }
    CHECK(thrown);
    CHECK(health(sim, near) == doctest::Approx(990));
    CHECK(health(sim, far) == doctest::Approx(1000));

    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", {800, 0, 0});
    const ObjectId safe = spawn(sim, ObjectKind::Object, "crate.e4p", {1500, 0, 0});
    sim.execute(cmd::ThrowAction{a, {800, 0, 0}, ThrowKind::Molotov, 5000, 250});
    run(sim, 3);
    CHECK(sim.fire().is_burning(crate));
    CHECK_FALSE(sim.fire().is_burning(safe));
}

TEST_CASE("violence: the thrower comes into range first") {
    Simulation sim(setup());
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const Vec3 target{5000, 0, 0};
    const auto spot = sim.throw_position(a, target);
    REQUIRE(spot);
    CHECK(distance_xy(*spot, target) < sim.combat_rules().throw_range);
    CHECK_FALSE(sim.throw_position(a, {1000, 0, 0}));
    sim.execute(cmd::ThrowAction{a, target, ThrowKind::Stone, 0, 0});
    run(sim, 60);
    CHECK(distance_xy(pos(sim, a), target) <= sim.combat_rules().throw_range);
    CHECK(sim.world().mover(a)->actions.empty());
}

TEST_CASE("violence: aiming, holstering and the aim target") {
    SimSetup s = setup();
    s.combat.aim_time = 1;
    Simulation sim(s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {1500, 0, 0});
    sim.execute(cmd::EquipWeapon{a, true});
    run(sim, 0.2f);
    CHECK(sim.equipment(a) == model::kEquipPistol);
    sim.execute(cmd::SetEquipment{a, model::kEquipRifle});
    sim.execute(cmd::AimAction{a, false});
    run(sim, 0.5f);
    CHECK_FALSE(sim.is_aiming(a));
    run(sim, 1);
    CHECK(sim.is_aiming(a));
    // Aiming: no wait before the shot, and the aim target shows while it shoots.
    set_combat(sim, a, CombatValue::Accuracy, 1);
    sim.execute(cmd::Shoot{a, b, ActionInsert::NewList});
    const auto shots = run(sim, 0.05f); // one tick: the shot goes at once
    CHECK(shots.size() == 1);
    CHECK(sim.aim_target(a) == b);
    CHECK(sim.is_aiming(a));
    sim.execute(cmd::AimAction{a, true});
    run(sim, 0.2f);
    CHECK_FALSE(sim.is_aiming(a));
    CHECK(sim.aim_target(a) == kNoObject);
    sim.execute(cmd::EquipWeapon{a, false});
    run(sim, 0.2f);
    CHECK(sim.equipment(a) == 0);
}

TEST_CASE("violence: armed gangsters and getaway cars shoot by themselves") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId cop = person(sim, "cop.e4p", {1000, 0, 0});
    const ObjectId psy = person(sim, "psychologist.e4p", {800, 100, 0});
    const ObjectId civ = person(sim, "", {300, 500, 0});
    set_combat(sim, g, CombatValue::Accuracy, 1);
    SUBCASE("nothing happens unless a script enabled auto target") {
        CHECK(run(sim, 3).empty());
        CHECK(sim.aim_target(g) == kNoObject);
    }
    set_combat(sim, g, CombatValue::AutoTarget, 1);
    SUBCASE("a gangster picks the nearest squad member, not the psychologist, not civilians") {
        const auto shots = run(sim, 3);
        REQUIRE(!shots.empty());
        CHECK(shots[0].target == cop);
        CHECK(sim.aim_target(g) == cop);
        CHECK(health(sim, civ) <= 1000);
        CHECK(health(sim, psy) == doctest::Approx(1000));
        CHECK(health(sim, cop) < 1000);
    }
    SUBCASE("the psychologist is a target when scripts say so") {
        sim.execute(cmd::SetPersonValue{cop, PersonValue::Life, 1000});
        sim.execute(cmd::InjurePerson{cop, InjuryReason::Unknown});
        set_combat(sim, g, CombatValue::ShootAtPsychologist, 1);
        const auto shots = run(sim, 3);
        REQUIRE(!shots.empty());
        CHECK(shots[0].target == psy);
    }
    SUBCASE("a primary target is preferred, even a civilian") {
        sim.execute(cmd::SetCombat{g, CombatValue::PrimaryTarget, 0, civ});
        const auto shots = run(sim, 2);
        REQUIRE(!shots.empty());
        CHECK(shots[0].target == civ);
    }
    SUBCASE("auto target off: no shots") {
        set_combat(sim, g, CombatValue::AutoTarget, 0);
        CHECK(run(sim, 3).empty());
        CHECK(sim.aim_target(g) == kNoObject);
    }
    SUBCASE("police with a drawn weapon shoot gangsters, unarmed police do not") {
        CHECK(run(sim, 0.5f).size() <= 1); // only the gangster fires
        const ObjectId cop2 = person(sim, "cop.e4p", {-500, 0, 0});
        set_combat(sim, cop2, CombatValue::AutoTarget, 1);
        set_combat(sim, g, CombatValue::AutoTarget, 0);
        std::size_t from_cop2 = 0;
        for (const auto& sh : run(sim, 2)) {
            from_cop2 += sh.shooter == cop2 ? 1 : 0;
        }
        CHECK(from_cop2 == 0);
        sim.execute(cmd::EquipWeapon{cop2, true});
        for (const auto& sh : run(sim, 2)) {
            from_cop2 += sh.shooter == cop2 ? 1 : 0;
        }
        CHECK(from_cop2 > 0);
    }
}

TEST_CASE("violence: a getaway car with a rifle fires out of the window until auto shoot is off") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {0, 0, 0});
    const ObjectId cop = person(sim, "cop.e4p", {1200, 400, 0});
    make_sturdy(sim, cop);
    CHECK(run(sim, 2).empty()); // no rifle yet
    set_combat(sim, car, CombatValue::Rifle, 1);
    CHECK(run(sim, 2).empty()); // a rifle alone is not enough
    set_combat(sim, car, CombatValue::AutoShoot, 1);
    CHECK(!run(sim, 3).empty());
    set_combat(sim, car, CombatValue::AutoShoot, 0);
    run(sim, 0.5f);
    CHECK(run(sim, 3).empty());
}

TEST_CASE("violence: an armed person that is shot at returns fire, an unarmed or busy one does not") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId cop = person(sim, "cop.e4p", {1000, 0, 0});
    make_sturdy(sim, cop);
    set_combat(sim, g, CombatValue::Accuracy, 1);
    SUBCASE("unarmed: nothing") {
        sim.execute(cmd::Shoot{g, cop});
        for (const auto& sh : run(sim, 4)) {
            CHECK(sh.shooter == g);
        }
    }
    SUBCASE("armed: shoots back") {
        sim.execute(cmd::EquipWeapon{cop, true});
        run(sim, 0.2f);
        sim.execute(cmd::Shoot{g, cop});
        bool back = false;
        for (const auto& sh : run(sim, 4)) {
            back = back || (sh.shooter == cop && sh.target == g);
        }
        CHECK(back);
    }
    SUBCASE("armed but under orders: keeps to them") {
        sim.execute(cmd::EquipWeapon{cop, true});
        sim.execute(cmd::Wait{cop, 3, ActionInsert::Append});
        sim.execute(cmd::Shoot{g, cop});
        for (const auto& sh : run(sim, 2)) {
            CHECK(sh.shooter == g);
        }
    }
    SUBCASE("the legacy rules: no return fire") {
        SimSetup l = setup();
        l.combat = CombatRules::legacy();
        Simulation lsim(l);
        const ObjectId lg = person(lsim, "gangster.e4p", {0, 0, 0});
        const ObjectId lc = person(lsim, "cop.e4p", {1000, 0, 0});
        lsim.execute(cmd::EquipWeapon{lc, true});
        run(lsim, 0.2f);
        lsim.execute(cmd::Shoot{lg, lc});
        for (const auto& sh : run(lsim, 4)) {
            CHECK(sh.shooter == lg);
        }
    }
}
