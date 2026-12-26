// Violence in the simulation: shots (the legacy instant mode and the ballistic default),
// blocking, stray hits, rate of fire, range, per-unit stats, fists, thrown things, aiming, units
// that shoot by themselves (docs/sim.md, "Violence"). Ballistics (sight, distance, hit zones,
// cover, vests, bleeding) are further down. The simulation's random numbers have a fixed seed.
#include "sim_test_maps.hpp"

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
    // The shots themselves: bystanders do not run from them here (test_gangsters.cpp does that).
    s.gangsters.shot_panic_range = 0;
    // One round per interval, no reloads: tests that count shots (the firing pattern has its own).
    for (WeaponProfile& w : s.combat.weapons) {
        w.burst = 1;
        w.magazine = 0;
    }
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

TEST_CASE("violence: a fleeing armed suspect carries out a scripted shot before running") {
    Simulation sim(test::flat_map(), setup());
    const ObjectId suspect = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId target = person(sim, "", {500, 0, 0});
    sim.execute(cmd::SetPersonBehaviour{suspect, cmd::BehaviourSetting::Behaviour,
                                        static_cast<float>(GangsterBehaviour::CivilArmed), false, {}});
    sim.execute(cmd::SetPersonBehaviour{suspect, cmd::BehaviourSetting::Fleeing, 0, true, {}});
    sim.execute(cmd::SetEquipment{suspect, model::kEquipRifle});
    sim.execute(cmd::Wait{suspect, 0.1f, ActionInsert::NewList});
    sim.execute(cmd::Shoot{suspect, target, ActionInsert::Append});
    const auto shots = run(sim, 0.5f);
    REQUIRE_FALSE(shots.empty());
    CHECK(shots.front().shooter == suspect);
    CHECK(sim.persons().find(suspect)->fleeing);
}

TEST_CASE("violence: the legacy mode shoots instantly and always hits, outside open house walls") {
    SimSetup s = setup();
    s.combat = CombatRules::legacy();
    s.combat.aim_time = 0;
    s.combat.accuracy = 0;
    Simulation sim(s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {1500, 0, 0});
    spawn(sim, ObjectKind::Vehicle, "car.e4p", {700, 0, 0}); // a wall in between: ignored
    SUBCASE("both people outside") {}
    SUBCASE("the target is inside") {
        const auto room = spawn(sim, ObjectKind::OpenHouse, "", {1500, 0, 0});
        sim.execute(cmd::SetPersonBehaviour{b, cmd::BehaviourSetting::EnteredHouse, 0, false, {}, room});
        REQUIRE(sim.world().mover(b)->house == room);
    }
    SUBCASE("the shooter is inside") {
        const auto room = spawn(sim, ObjectKind::OpenHouse, "", {});
        sim.execute(cmd::SetPersonBehaviour{a, cmd::BehaviourSetting::EnteredHouse, 0, false, {}, room});
        REQUIRE(sim.world().mover(a)->house == room);
    }
    sim.execute(cmd::Shoot{a, b});
    const auto shots = run(sim, 3);
    // Cars and other cover are ignored, the walls of an open house are not.
    if (sim.world().mover(a)->house != sim.world().mover(b)->house) {
        CHECK(shots.empty());
        CHECK(health(sim, b) == doctest::Approx(1000));
        CHECK_FALSE(sim.world().mover(a)->actions.empty()); // on the way to where it can see the target
        return;
    }
    REQUIRE(shots.size() == 1); // one shot per action
    CHECK(shots[0].hit == b);
    CHECK(shots[0].travel == 0);
    CHECK(shots[0].hit_zone == static_cast<std::uint8_t>(HitZone::Torso));
    CHECK(health(sim, b) == doctest::Approx(900)); // no zone factor, no bleeding
    CHECK(sim.persons().find(b)->bleeding == 0);
    CHECK(sim.world().mover(a)->actions.empty());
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
    SUBCASE("perfect aim never misses: the chest, every time") {
        set_combat(sim, a, CombatValue::Accuracy, 1);
        sim.execute(cmd::Shoot{a, b}); // one order: it keeps firing at the target
        const auto shots = run(sim, 1);
        REQUIRE(shots.size() >= 8);
        for (const auto& sh : shots) {
            CHECK(sh.hit == b);
            CHECK(sh.hit_zone == static_cast<std::uint8_t>(HitZone::Torso));
            CHECK(sh.travel == doctest::Approx(1000.0f / s.combat.bullet_speed).epsilon(0.05));
        }
    }
    SUBCASE("a poor shot misses some") {
        set_combat(sim, a, CombatValue::Accuracy, 0.5f);
        sim.execute(cmd::Shoot{a, b});
        const auto shots = run(sim, 4.2f);
        REQUIRE(shots.size() >= 40);
        int hits = 0;
        for (std::size_t i = 0; i < 40; ++i) {
            const bool hit = shots[i].hit == b;
            hits += hit ? 1 : 0;
            CHECK((hit ? shots[i].hit_zone != 0 : shots[i].hit_zone == 0));
        }
        CHECK(hits > 5);
        CHECK(hits < 35);
        CHECK(health(sim, b) < 1e6f);
    }
}

TEST_CASE("violence: a car is thin cover, a person in the line takes the shot") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {1500, 0, 0});
    set_combat(sim, a, CombatValue::Accuracy, 1);
    set_combat(sim, a, CombatValue::Power, 100);
    SUBCASE("a car in between is cover: it stops the shot and is damaged") {
        const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {700, 0, 0});
        const float energy = sim.fire().energy(car);
        sim.execute(cmd::Shoot{a, b});
        const auto shots = run(sim, 1);
        REQUIRE(shots.size() == 1);
        CHECK_FALSE(shots[0].pierced);
        CHECK(shots[0].hit == car);
        CHECK(health(sim, b) == doctest::Approx(1000));
        CHECK(sim.fire().energy(car) < energy);
    }
    SUBCASE("a mod's vehicle_pass: through cars one behind the other, the third stops what is left") {
        SimSetup thin = setup();
        thin.combat.vehicle_pass = 0.5f;
        Simulation sim2(thin);
        const ObjectId a2 = person(sim2, "gangster.e4p", {0, 0, 0});
        const ObjectId b2 = person(sim2, "", {1500, 0, 0});
        set_combat(sim2, a2, CombatValue::Accuracy, 1);
        set_combat(sim2, a2, CombatValue::Power, 100);
        const ObjectId c1 = spawn(sim2, ObjectKind::Vehicle, "car.e4p", {400, 0, 0});
        spawn(sim2, ObjectKind::Vehicle, "car.e4p", {700, 0, 0});
        const ObjectId c3 = spawn(sim2, ObjectKind::Vehicle, "car.e4p", {1000, 0, 0});
        sim2.execute(cmd::Shoot{a2, b2});
        const auto shots = run(sim2, 1);
        REQUIRE(shots.size() == 1);
        CHECK(shots[0].pierced == c1);
        CHECK(shots[0].hit == c3); // 100, 50, 25, then 12.5 is below a fifth
        CHECK(health(sim2, b2) == doctest::Approx(1000));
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
        std::vector<float> times;
        for (int i = 0; i < 120; ++i) {
            sim.tick();
            for (const auto& e : sim.events()) {
                if (std::holds_alternative<event::ShotFired>(e)) {
                    times.push_back(static_cast<float>(sim.time()));
                }
            }
        }
        REQUIRE(times.size() >= 2);
        CHECK(times[1] - times[0] == doctest::Approx(2.0f).epsilon(0.05));
    }
    SUBCASE("a target out of the script's range: walk up, then shoot") {
        set_combat(sim, a, CombatValue::Range, 400);
        sim.execute(cmd::Shoot{a, b});
        const auto shots = run(sim, 15);
        REQUIRE(!shots.empty());
        // Measured at the shot: the target runs from it afterwards (docs/sim.md "Gangsters and crowds").
        CHECK(distance_xy(shots[0].origin, shots[0].impact) <= 400 * 1.06f);
        CHECK(pos(sim, a).x > 500);
    }
    SUBCASE("stats of the prototype") {
        const ObjectId sn = person(sim, "sniper.e4p", {0, 200, 0});
        const Simulation::ShotStats st = sim.shot_stats(sn);
        CHECK(st.power == 333);
        CHECK(st.accuracy == 1);
        CHECK(st.interval == doctest::Approx(0.5f));
        CHECK(st.range == s.combat.sight_range); // not set: whatever it can see
        CHECK(st.weapon == WeaponKind::Gangster);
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
    s.arrest.fight_back = false; // counts one side's blows: the victim does not answer here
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

// --- Ballistics ------------------------------------------------------------------------

namespace {

// Squad police whose prototype has Shot resistance (KH's BPOLh: 100) wear a vest; an OpenEmery
// prototype may give one itself.
SimSetup ballistic_setup() {
    SimSetup s = setup();
    model::UnitPrototype police;
    police.person = model::PersonPrototype{};
    police.person->role = 2;
    police.person->squad_type = 2;
    police.person->resistance[static_cast<std::size_t>(InjuryReason::Shot)] = 100;
    s.units["police.e4p"] = police;
    model::UnitPrototype vested;
    vested.person = model::PersonPrototype{};
    vested.person->vest = 0.5f;
    s.units["vested.e4p"] = vested;
    return s;
}

// A house of 400 x 400, 500 high, around `at`.
model::MapObject house_at(std::uint32_t id, Vec3 at, float half = 200, float height = 500) {
    model::MapObject h;
    h.kind = model::MapObjectKind::House;
    h.id = id;
    h.name = "house";
    h.position = at;
    h.bounds = {at - Vec3{half, half, 0}, at + Vec3{half, half, height}};
    return h;
}

const PersonState& state(const Simulation& sim, ObjectId id) {
    const PersonState* p = sim.persons().find(id);
    REQUIRE(p);
    return *p;
}

// Hits of one Shoot order of `shots` shots at a sturdy person `distance` away.
int hits_at(float distance, int shots) {
    Simulation sim(setup());
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {distance, 0, 0});
    make_sturdy(sim, b);
    set_combat(sim, a, CombatValue::Interval, 0.01f); // every tick
    set_combat(sim, a, CombatValue::Power, 1);
    sim.execute(cmd::Shoot{a, b});
    const auto fired = run(sim, static_cast<float>(shots) * sim.dt() + 0.01f);
    REQUIRE(fired.size() >= static_cast<std::size_t>(shots));
    int hits = 0;
    for (int i = 0; i < shots; ++i) {
        hits += fired[static_cast<std::size_t>(i)].hit == b ? 1 : 0;
    }
    return hits;
}

} // namespace

TEST_CASE("ballistics: one order fires until the target is down, in a blood puddle") {
    // The gunfight bug: a Shoot order fired once, so a fight took a click per shot.
    Simulation sim(setup());
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {800, 0, 0});
    set_combat(sim, a, CombatValue::Accuracy, 1);
    set_combat(sim, a, CombatValue::Interval, 0.5f);
    sim.execute(cmd::Shoot{a, b});
    const auto shots = run(sim, 10);
    CHECK(shots.size() > 1);
    const PersonState& p = state(sim, b);
    CHECK(p.injured);
    CHECK(p.reason == InjuryReason::Shot);
    CHECK(p.blood_puddle);
    CHECK(sim.world().mover(a)->actions.empty());
    REQUIRE(!shots.empty());
    CHECK(shots.back().hit == b); // no shot after it went down
}

TEST_CASE("ballistics: a vehicle gets a burst and loses energy") {
    Simulation sim(setup());
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {1200, 0, 0});
    set_combat(sim, a, CombatValue::Accuracy, 1);
    set_combat(sim, a, CombatValue::Interval, 0.5f);
    const float energy = sim.fire().energy(car);
    sim.execute(cmd::Shoot{a, car});
    const auto shots = run(sim, 5);
    REQUIRE(shots.size() == static_cast<std::size_t>(sim.combat_rules().object_burst));
    for (const auto& sh : shots) {
        CHECK(sh.hit == car);
        CHECK(sh.hit_zone == 0);
    }
    CHECK(sim.world().mover(a)->actions.empty());
    CHECK(sim.fire().energy(car) ==
          doctest::Approx(energy - 3 * sim.combat_rules().power * sim.combat_rules().vehicle_damage));
}

TEST_CASE("ballistics: accuracy falls off with distance, per weapon") {
    Simulation sim(setup());
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const Simulation::ShotStats pistol = sim.shot_stats(g);
    CHECK(pistol.weapon == WeaponKind::Gangster);
    const float eff = pistol.effective_range;
    CHECK(sim.aim_spread(pistol, eff * 0.5f) == doctest::Approx(sim.aim_spread(pistol, eff)));
    CHECK(sim.aim_spread(pistol, eff * 3) > 2 * sim.aim_spread(pistol, eff));
    sim.execute(cmd::SetEquipment{g, model::kEquipRifle});
    const Simulation::ShotStats rifle = sim.shot_stats(g);
    CHECK(rifle.weapon == WeaponKind::Rifle);
    CHECK(rifle.power == doctest::Approx(sim.combat_rules().power * 2));
    CHECK(sim.aim_spread(rifle, eff * 3) == doctest::Approx(sim.aim_spread(rifle, eff))); // still within its range
    // Shots at a body near and far.
    CHECK(hits_at(600, 60) > 36);
    CHECK(hits_at(5000, 60) < 12);
}

TEST_CASE("ballistics: the zone is where the ray crosses the body") {
    // The shooter aims at the target's chest; a bystander in the line takes the shot at the
    // height the bullet has there. Perfect aim: no random error.
    SimSetup s = setup();
    Simulation sim(s);
    const CombatRules& r = sim.combat_rules();
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    set_combat(sim, a, CombatValue::Accuracy, 1);
    set_combat(sim, a, CombatValue::Power, 100);
    auto shoot = [&](ObjectId target) {
        sim.execute(cmd::Shoot{a, target});
        const auto shots = run(sim, 0.1f);
        REQUIRE(shots.size() == 1);
        return shots[0];
    };
    SUBCASE("head: the target stands high, the bullet climbs") {
        const ObjectId high = person(sim, "", {2000, 0, 300});
        const ObjectId by = person(sim, "", {120, 0, 0});
        const auto sh = shoot(high);
        CHECK(sh.hit == by);
        CHECK(sh.hit_zone == static_cast<std::uint8_t>(HitZone::Head));
        CHECK(health(sim, by) == doctest::Approx(1000 - 100 * r.zone_damage[1]).epsilon(0.01));
        CHECK(state(sim, by).bleeding == doctest::Approx(r.zone_bleeding[1]));
    }
    SUBCASE("legs: the shooter stands high, the bullet falls") {
        // The muzzle is 385 up and aims at a chest 72 up 2000 away: near the target the bullet is
        // about 40 above the feet of a bystander standing 50 up (a step), below its legs line.
        sim.execute(cmd::SetPosition{a, {0, 0, 300}});
        const ObjectId low = person(sim, "", {2000, 0, 0});
        const ObjectId by = person(sim, "", {1900, 0, 50});
        const auto sh = shoot(low);
        CHECK(sh.hit == by);
        CHECK(sh.hit_zone == static_cast<std::uint8_t>(HitZone::Legs));
        CHECK(health(sim, by) == doctest::Approx(1000 - 100 * r.zone_damage[4]).epsilon(0.01));
    }
    SUBCASE("arms: chest high, off the middle") {
        const ObjectId b = person(sim, "", {2000, 0, 0});
        const ObjectId by = person(sim, "", {1000, 22, 0});
        const auto sh = shoot(b);
        CHECK(sh.hit == by);
        CHECK(sh.hit_zone == static_cast<std::uint8_t>(HitZone::Arms));
        CHECK(health(sim, by) == doctest::Approx(1000 - 100 * r.zone_damage[3]).epsilon(0.01));
    }
    SUBCASE("torso: straight at the chest") {
        const ObjectId b = person(sim, "", {1000, 0, 0});
        const auto sh = shoot(b);
        CHECK(sh.hit == b);
        CHECK(sh.hit_zone == static_cast<std::uint8_t>(HitZone::Torso));
        CHECK(sh.impact.z > r.legs_height);
        CHECK(sh.impact.z < r.head_height);
        CHECK(health(sim, b) == doctest::Approx(1000 - 100 * r.zone_damage[2]).epsilon(0.01));
    }
}

TEST_CASE("ballistics: houses stop shots, low objects and a house beside the target do not") {
    auto map = test::flat_map();
    SUBCASE("a target beside a house is hit (its bounding circle used to swallow the shot)") {
        map.objects.push_back(house_at(50, {500, 260, 0}));
        Simulation sim(map, setup());
        const ObjectId a = person(sim, "gangster.e4p", {-1500, 0, 0});
        const ObjectId b = person(sim, "", {500, 0, 0});
        make_sturdy(sim, b);
        set_combat(sim, a, CombatValue::Accuracy, 1);
        set_combat(sim, a, CombatValue::Interval, 0.2f);
        CHECK(sim.can_see(a, b));
        sim.execute(cmd::Shoot{a, b});
        const auto shots = run(sim, 1);
        REQUIRE(!shots.empty());
        for (const auto& sh : shots) {
            CHECK(sh.hit == b);
        }
    }
    SUBCASE("a wide flat object (a square, a kerb) lets shots over it") {
        model::MapObject plaza;
        plaza.kind = model::MapObjectKind::Object;
        plaza.id = 51;
        plaza.position = {0, 0, 0};
        plaza.bounds = {{-1000, -1000, 0}, {1000, 1000, 5}};
        map.objects.push_back(plaza);
        Simulation sim(map, setup());
        const ObjectId a = person(sim, "gangster.e4p", {-1500, 0, 0});
        const ObjectId b = person(sim, "", {1500, 0, 0});
        set_combat(sim, a, CombatValue::Accuracy, 1);
        sim.execute(cmd::Shoot{a, b});
        const auto shots = run(sim, 0.5f);
        REQUIRE(shots.size() == 1);
        CHECK(shots[0].hit == b);
    }
    SUBCASE("a wild shot past a house's corner stops in its wall") {
        map.objects.push_back(house_at(50, {0, 0, 0}));
        Simulation sim(map, setup());
        const ObjectId house = ObjectId{50};
        const ObjectId a = person(sim, "gangster.e4p", {-1500, 0, 0});
        const ObjectId b = person(sim, "", {1500, 420, 0}); // seen just past the house
        make_sturdy(sim, b);
        set_combat(sim, a, CombatValue::Accuracy, 0);
        set_combat(sim, a, CombatValue::Interval, 0.01f);
        set_combat(sim, a, CombatValue::Power, 1);
        CHECK(sim.can_see(a, b));
        sim.execute(cmd::Shoot{a, b});
        const auto shots = run(sim, 4);
        int walls = 0;
        for (const auto& sh : shots) {
            if (sh.hit == house) {
                ++walls;
                CHECK(sh.impact.x < 0); // its near side
            }
        }
        CHECK(walls > 0);
        CHECK(sim.world().combat(house).shot_damage > 0);
    }
}

TEST_CASE("ballistics: sight decides whom a unit can shoot") {
    auto map = test::flat_map();
    map.objects.push_back(house_at(50, {0, 0, 0}));
    SUBCASE("houses and hills hide, open ground does not") {
        // A ridge across x = 0, 300 high, south of the house.
        for (int row = 0; row < 20; ++row) {
            for (int col = 29; col <= 35; ++col) {
                map.terrain.heights[static_cast<std::size_t>(row * 65 + col)] = 300;
            }
        }
        Simulation sim(map, setup());
        const ObjectId a = person(sim, "", {-1000, 0, 0});
        const ObjectId behind_house = person(sim, "", {1000, 0, 0});
        const ObjectId open = person(sim, "", {-1000, 1500, 0});
        const ObjectId behind_hill = person(sim, "", {1000, -1600, 0});
        const ObjectId a2 = person(sim, "", {-1000, -1600, 0});
        CHECK_FALSE(sim.can_see(a, behind_house));
        CHECK(sim.can_see(a, open));
        CHECK_FALSE(sim.can_see(a2, behind_hill));
    }
    SUBCASE("a gangster shoots the policeman it sees, not the nearer one behind the house") {
        Simulation sim(map, setup());
        const ObjectId g = person(sim, "gangster.e4p", {-1000, 0, 0});
        const ObjectId hidden = person(sim, "cop.e4p", {500, 0, 0});
        const ObjectId seen = person(sim, "cop.e4p", {-1000, 1800, 0});
        set_combat(sim, g, CombatValue::AutoTarget, 1);
        const auto shots = run(sim, 3);
        REQUIRE(!shots.empty());
        CHECK(shots[0].target == seen);
        (void)hidden;
    }
    SUBCASE("an order at a hidden target: the shooter moves until it sees it") {
        Simulation sim(map, setup());
        const ObjectId g = person(sim, "gangster.e4p", {-1000, 0, 0});
        const ObjectId b = person(sim, "", {800, 0, 0});
        make_sturdy(sim, b);
        sim.execute(cmd::Shoot{g, b});
        const auto shots = run(sim, 30);
        REQUIRE(!shots.empty());
        CHECK(distance_xy(shots[0].origin, {-1000, 0, 0}) > 100);
    }
}

TEST_CASE("ballistics: vests stop pistol rounds to the torso, not rifle rounds or head shots") {
    Simulation sim(ballistic_setup());
    const CombatRules& r = sim.combat_rules();
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    set_combat(sim, a, CombatValue::Accuracy, 1);
    auto first_shot = [&](ObjectId target) {
        sim.execute(cmd::Shoot{a, target, ActionInsert::NewList});
        const auto shots = run(sim, 0.1f);
        REQUIRE(shots.size() == 1);
        return shots[0];
    };
    SUBCASE("a squad policeman with Shot resistance wears a vest; other prototypes as they say") {
        const ObjectId cop = person(sim, "police.e4p", {800, 0, 0});
        CHECK(state(sim, cop).vest == doctest::Approx(r.vest_protection));
        CHECK(state(sim, cop).vest_from_resistance);
        const ObjectId v = person(sim, "vested.e4p", {800, 300, 0});
        CHECK(state(sim, v).vest == doctest::Approx(0.5f));
        const ObjectId civ = person(sim, "", {800, 600, 0});
        CHECK(state(sim, civ).vest == 0);
        sim.execute(cmd::SetPersonValue{civ, PersonValue::Vest, 0.9f});
        CHECK(state(sim, civ).vest == doctest::Approx(0.9f));
    }
    SUBCASE("a pistol round to the vest: blunt damage, no bleeding") {
        const ObjectId cop = person(sim, "police.e4p", {800, 0, 0});
        set_combat(sim, a, CombatValue::Power, 100);
        const auto sh = first_shot(cop);
        // The torso, marked as stopped by the vest (the view shows no blood).
        CHECK(sh.hit_zone == static_cast<std::uint8_t>(static_cast<unsigned>(HitZone::Torso) | kHitZoneStopped));
        // The resistance is the vest: it does not also halve the damage.
        CHECK(health(sim, cop) == doctest::Approx(1000 - 100 * r.zone_damage[2] * (1 - r.vest_protection)));
        CHECK(state(sim, cop).bleeding == 0);
    }
    SUBCASE("a rifle round goes through the vest") {
        const ObjectId cop = person(sim, "police.e4p", {800, 0, 0});
        sim.execute(cmd::SetEquipment{a, model::kEquipRifle});
        const float power = sim.shot_stats(a).power;
        const float stop = r.vest_protection * (1 - r.weapons[1].vest_piercing);
        REQUIRE(stop < r.vest_stop);
        first_shot(cop);
        CHECK(health(sim, cop) == doctest::Approx(1000 - power * r.zone_damage[2] * (1 - stop)).epsilon(0.01));
        CHECK(state(sim, cop).bleeding == doctest::Approx(r.zone_bleeding[2] * (1 - stop)));
    }
    SUBCASE("the head is not covered") {
        const ObjectId high = person(sim, "", {2000, 0, 300});
        const ObjectId cop = person(sim, "police.e4p", {120, 0, 0});
        set_combat(sim, a, CombatValue::Power, 100);
        const auto sh = first_shot(high);
        CHECK(sh.hit == cop);
        CHECK(sh.hit_zone == static_cast<std::uint8_t>(HitZone::Head));
        CHECK(health(sim, cop) == doctest::Approx(1000 - 100 * r.zone_damage[1]).epsilon(0.01));
    }
}

TEST_CASE("ballistics: Shot resistance lessens shots, as the original's prototypes and scripts set it") {
    Simulation sim(setup());
    const ObjectId p = person(sim, "", {0, 0, 0});
    sim.execute(cmd::SetPersonResistance{p, InjuryReason::Shot, 100});
    sim.execute(cmd::HurtPerson{p, InjuryReason::Shot, 100});
    CHECK(health(sim, p) == doctest::Approx(1000));
    sim.execute(cmd::HurtPerson{p, InjuryReason::Shot, 150});
    CHECK(health(sim, p) == doctest::Approx(950));
    CHECK(state(sim, p).reason == InjuryReason::Shot);
    sim.execute(cmd::HurtPerson{p, InjuryReason::Unknown, 100});
    CHECK(health(sim, p) == doctest::Approx(850)); // other reasons as before
    // BFERF and KH make a person invulnerable with 999999.
    sim.execute(cmd::SetPersonResistance{p, InjuryReason::Shot, 999999});
    sim.execute(cmd::HurtPerson{p, InjuryReason::Shot, 1000});
    CHECK(health(sim, p) == doctest::Approx(850));
    sim.execute(cmd::SetPersonResistance{p, InjuryReason::Energy, 0.5f});
    sim.execute(cmd::HurtPerson{p, InjuryReason::Energy, 1});
    CHECK(health(sim, p) == doctest::Approx(849.5f));
    CHECK(state(sim, p).reason == InjuryReason::Energy);
    CHECK_FALSE(state(sim, p).injured);
}

TEST_CASE("ballistics: bleeding takes health, then life, until a medic treats it") {
    SimSetup s = setup();
    Simulation sim(s);
    SUBCASE("a bleeding person goes down, shot, in a blood puddle") {
        const ObjectId p = person(sim, "", {0, 0, 0});
        sim.execute(cmd::SetPersonValue{p, PersonValue::Health, 50});
        sim.execute(cmd::SetPersonValue{p, PersonValue::Bleeding, 10});
        run(sim, 4);
        CHECK_FALSE(state(sim, p).injured);
        run(sim, 2);
        CHECK(state(sim, p).injured);
        CHECK(state(sim, p).reason == InjuryReason::Shot);
        CHECK(state(sim, p).blood_puddle);
    }
    SUBCASE("the injured lose life faster while they bleed") {
        const ObjectId calm = person(sim, "", {0, 0, 0});
        const ObjectId bleeding = person(sim, "", {300, 0, 0});
        sim.execute(cmd::InjurePerson{calm, InjuryReason::Shot});
        sim.execute(cmd::InjurePerson{bleeding, InjuryReason::Shot});
        sim.execute(cmd::SetPersonValue{bleeding, PersonValue::Bleeding, 20});
        run(sim, 10);
        const float lost_calm = 1000 - state(sim, calm).life;
        const float lost_bleeding = 1000 - state(sim, bleeding).life;
        CHECK(lost_calm == doctest::Approx(10 * 2).epsilon(0.05));
        CHECK(lost_bleeding == doctest::Approx(10 * (2 + 20 * s.combat.bleed_life_factor)).epsilon(0.05));
    }
    SUBCASE("treatment stops it") {
        const ObjectId medic = person(sim, "", {0, 0, 0});
        const ObjectId down = person(sim, "", {40, 0, 0});
        const ObjectId walking = person(sim, "", {0, 40, 0});
        sim.execute(cmd::InjurePerson{down, InjuryReason::Shot});
        sim.execute(cmd::SetPersonValue{down, PersonValue::Bleeding, 10});
        sim.execute(cmd::SetPersonValue{walking, PersonValue::Bleeding, 5});
        sim.execute(cmd::Heal{medic, walking}); // not injured, but bleeding: dressed
        run(sim, 2);
        CHECK(state(sim, walking).bleeding == 0);
        sim.execute(cmd::Heal{medic, down, false, ActionInsert::NewList});
        run(sim, 1);
        CHECK(state(sim, down).bleeding == 0);
    }
    SUBCASE("other injuries leave no blood") {
        const ObjectId p = person(sim, "", {0, 0, 0});
        sim.execute(cmd::InjurePerson{p, InjuryReason::Fire});
        CHECK_FALSE(state(sim, p).blood_puddle);
    }
}

TEST_CASE("ballistics: the legacy rules know no zones, bleeding or cover") {
    SimSetup s = setup();
    s.combat = CombatRules::legacy();
    s.combat.aim_time = 0;
    auto map = test::flat_map();
    bool house = false;
    SUBCASE("a car in between") {}
    SUBCASE("a house in between") {
        house = true;
        map.objects.push_back(house_at(50, {700, 0, 0}, 100));
    }
    Simulation sim(map, s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {1500, 0, 0});
    if (house) {
        REQUIRE_FALSE(sim.can_see(a, b));
    } else {
        spawn(sim, ObjectKind::Vehicle, "car.e4p", {700, 0, 0});
    }
    sim.execute(cmd::Shoot{a, b});
    const auto shots = run(sim, 2);
    REQUIRE(shots.size() == 1);
    CHECK(shots[0].hit == b);
    CHECK_FALSE(shots[0].pierced);
    CHECK(health(sim, b) == doctest::Approx(1000 - s.combat.power));
    CHECK(state(sim, b).bleeding == 0);
}

TEST_CASE("violence: a long gun can be a submachine gun, and the shot says so") {
    Simulation sim(setup());
    const ObjectId a = person(sim, "", {0, 0, 0});
    const ObjectId b = person(sim, "", {1000, 0, 0});
    sim.execute(cmd::SetEquipment{a, model::kEquipRifle});
    sim.tick();
    CHECK(sim.shot_stats(a).weapon == WeaponKind::Rifle);
    sim.execute(cmd::SetPersonValue{a, PersonValue::LongGun, 1.0f});
    sim.tick();
    const auto smg = sim.shot_stats(a);
    CHECK(smg.weapon == WeaponKind::Smg);
    CHECK(smg.effective_range < CombatRules{}.weapons[1].effective_range);
    sim.execute(cmd::Shoot{a, b, ActionInsert::NewList});
    const auto shots = run(sim, 2);
    REQUIRE_FALSE(shots.empty());
    CHECK(shots.front().weapon == static_cast<std::uint8_t>(WeaponKind::Smg));
    // A pistol stays a pistol.
    sim.execute(cmd::SetEquipment{a, model::kEquipPistol});
    sim.tick();
    CHECK(sim.shot_stats(a).weapon == WeaponKind::Pistol);
}

TEST_CASE("violence: guns fire in bursts, pause and reload") {
    SimSetup s = setup();
    s.combat.weapons = CombatRules{}.weapons; // the real firing pattern
    s.combat.weapons[0].burst = 2;            // pistol: double taps
    s.combat.weapons[0].magazine = 4;
    s.combat.weapons[0].reload = 3;
    s.combat.interval = 1;
    Simulation sim(s);
    const ObjectId a = person(sim, "", {0, 0, 0});
    const ObjectId b = person(sim, "", {800, 0, 0});
    sim.execute(cmd::SetEquipment{a, model::kEquipPistol});
    set_combat(sim, a, CombatValue::Power, 0.01f); // b stays up
    sim.execute(cmd::Shoot{a, b, ActionInsert::NewList});
    std::vector<float> times;
    const auto ticks = static_cast<int>(std::lround(6.0f / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            if (std::holds_alternative<event::ShotFired>(e)) {
                times.push_back(static_cast<float>(i) * sim.dt());
            }
        }
    }
    REQUIRE(times.size() >= 5);
    CHECK(times[1] - times[0] < 0.5f);  // a double tap
    CHECK(times[2] - times[1] >= 0.7f); // the pause (0.8 to 1.2 times the interval)
    CHECK(times[3] - times[2] < 0.5f);
    CHECK(times[4] - times[3] >= 2.9f); // the magazine is empty: a reload
}

TEST_CASE("behaviour: people run after a fight, near shots and when badly hurt; idle police take on a shooter") {
    SimSetup s = setup();
    s.gangsters.shot_panic_range = 0;
    Simulation sim(s);
    const ObjectId walker = person(sim, "", {0, 3000, 0});
    const auto top_speed = [&](ObjectId id, Vec3 to) {
        sim.execute(cmd::MoveTo{id, to});
        float top = 0;
        for (int i = 0; i < 40; ++i) {
            sim.tick();
            top = std::max(top, sim.world().mover(id)->speed);
        }
        return top;
    };
    const float walking = top_speed(walker, {2000, 3000, 0});
    CHECK(walking > 0);
    // A shot nearby: it runs for a while.
    const ObjectId g = person(sim, "gangster.e4p", {1500, 3300, 0});
    const ObjectId target = person(sim, "", {1600, 3600, 0});
    make_sturdy(sim, target);
    sim.execute(cmd::EquipWeapon{g, true});
    run(sim, 0.2f);
    sim.execute(cmd::Shoot{g, target, ActionInsert::NewList});
    run(sim, 0.5f);
    CHECK(top_speed(walker, {0, 3000, 0}) > walking * 1.5f);

    // Badly hurt: runs.
    Simulation sim2(s);
    const ObjectId hurt = person(sim2, "", {0, 0, 0});
    sim2.tick();
    const auto top2 = [&](Vec3 to) {
        sim2.execute(cmd::MoveTo{hurt, to});
        float top = 0;
        for (int i = 0; i < 40; ++i) {
            sim2.tick();
            top = std::max(top, sim2.world().mover(hurt)->speed);
        }
        return top;
    };
    const float calm = top2({2000, 0, 0});
    sim2.execute(cmd::SetPersonValue{hurt, PersonValue::Health, 100.0f});
    CHECK(top2({0, 0, 0}) > calm * 1.5f);
}

TEST_CASE("behaviour: an idle police officer draws and takes on a gangster who shoots") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId victim = person(sim, "", {600, 0, 0});
    const ObjectId cop = person(sim, "cop.e4p", {0, 1500, 0});
    const ObjectId idle_civ = person(sim, "", {0, -1500, 0});
    make_sturdy(sim, victim);
    make_sturdy(sim, g);
    sim.execute(cmd::AssignCommand{cop, "DrawWeapon"});
    sim.execute(cmd::EquipWeapon{g, true});
    run(sim, 0.2f);
    sim.execute(cmd::Shoot{g, victim, ActionInsert::NewList});
    bool cop_shot = false, civ_shot = false;
    for (const auto& sh : run(sim, 4)) {
        cop_shot = cop_shot || (sh.shooter == cop && sh.target == g);
        civ_shot = civ_shot || sh.shooter == idle_civ;
    }
    CHECK(cop_shot);
    CHECK_FALSE(civ_shot);
    CHECK(sim.equipment(cop) == model::kEquipPistol);
}

TEST_CASE("ballistics: a person on an open house floor has cover from outside shooters") {
    auto map = test::flat_map();
    auto floor = house_at(50, {0, 0, 0}, 250, 15);
    floor.kind = model::MapObjectKind::OpenHouse;
    map.objects.push_back(floor);
    Simulation sim(map, setup());
    const ObjectId shooter = person(sim, "gangster.e4p", {-800, 0, 0});
    const ObjectId target = person(sim, "", {100, 0, 15});
    sim.execute(cmd::Shoot{shooter, target});
    CHECK(run(sim, 2).empty());
    CHECK(pos(sim, shooter).x == -800);
    sim.execute(cmd::SetPosition{target, {-400, 0, 0}});
    sim.execute(cmd::Shoot{shooter, target});
    CHECK_FALSE(run(sim, 1).empty());
}
