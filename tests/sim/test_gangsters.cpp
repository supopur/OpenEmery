// Gangster behaviours, crowds and the active shooter (docs/sim.md "Gangsters and crowds").
#include "oe/model/vehicle_type.hpp"
#include "sim_test_maps.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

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
    s.combat.aim_time = 0;
    return s;
}

ObjectId person(Simulation& sim, const char* proto, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    const PlayerId owner = std::string(proto) == "cop.e4p" ? PlayerId{1} : kNoPlayer;
    sim.execute(cmd::Spawn{ObjectKind::Person, proto, "", at, 0, owner});
    return id;
}

void behave(Simulation& sim, ObjectId id, cmd::BehaviourSetting what, float value = 0, bool flag = false) {
    sim.execute(cmd::SetPersonBehaviour{id, what, value, flag, {}});
}

void set_behaviour(Simulation& sim, ObjectId id, GangsterBehaviour b) {
    behave(sim, id, cmd::BehaviourSetting::Behaviour, static_cast<float>(b));
}

void sturdy(Simulation& sim, ObjectId id) {
    sim.execute(cmd::SetPersonValue{id, PersonValue::MaxHealth, 1e6f});
    sim.execute(cmd::SetPersonValue{id, PersonValue::Health, 1e6f});
}

float health(const Simulation& sim, ObjectId id) {
    return sim.persons().find(id)->health;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

void crowd(Simulation& sim, std::int32_t id, cmd::CrowdOp op, ObjectId who = kNoObject, float value = 0,
           std::int32_t count = 0, bool flag = false, Vec3 point = {}) {
    sim.execute(cmd::SetCrowd{id, op, who, value, count, flag, point});
}

// What a run saw: shots and the names of script events.
struct Seen {
    std::vector<event::ShotFired> shots;
    std::vector<std::string> events;
    bool event(const char* name) const {
        return std::find(events.begin(), events.end(), name) != events.end();
    }
    std::size_t shots_by(ObjectId who) const {
        const auto by = [&](const event::ShotFired& s) { return s.shooter == who; };
        return static_cast<std::size_t>(std::count_if(shots.begin(), shots.end(), by));
    }
};

Seen run(Simulation& sim, float seconds) {
    Seen seen;
    std::uint64_t last = 0;
    if (const auto& v = sim.world().events().view(); v && !v->recent.empty()) {
        last = v->recent.back().seq;
    }
    const auto ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            if (const auto* s = std::get_if<event::ShotFired>(&e)) {
                seen.shots.push_back(*s);
            }
        }
        for (const RecentEventEntry& r : sim.world().events().view()->recent) {
            if (r.seq > last) {
                seen.events.push_back(r.event);
                last = r.seq;
            }
        }
    }
    return seen;
}

} // namespace

TEST_CASE("gangsters: a gangster whose behaviour no script set does nothing by itself") {
    Simulation sim(setup());
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId cop = person(sim, "cop.e4p", {1500, 0, 0});
    sim.execute(cmd::EquipWeapon{g, true});
    CHECK(run(sim, 3).shots_by(g) == 0);
    CHECK(health(sim, cop) == doctest::Approx(1000));
}

TEST_CASE("gangsters: ATTACKSQUAD shoots the police it sees and not civilians; the aim target is set") {
    Simulation sim(setup());
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId cop = person(sim, "cop.e4p", {1500, 0, 0});
    const ObjectId civ = person(sim, "", {600, 600, 0});
    sturdy(sim, cop);
    set_behaviour(sim, g, GangsterBehaviour::AttackSquad);
    const Seen seen = run(sim, 3);
    REQUIRE(seen.shots_by(g) > 0);
    for (const auto& s : seen.shots) {
        if (s.shooter == g) {
            CHECK(s.target == cop);
        }
    }
    CHECK(sim.aim_target(g) == cop);
    CHECK(health(sim, civ) == doctest::Approx(1000));
    SUBCASE("role civilian switches it off (mission 16's negotiation)") {
        sim.execute(cmd::SetPersonValue{g, PersonValue::Role, static_cast<float>(PersonRole::Civilian)});
        run(sim, 2); // the shot under way ends
        CHECK(run(sim, 3).shots_by(g) == 0);
    }
}

TEST_CASE("gangsters: CIVILARMED and CIVILUNARMED wait for their script") {
    Simulation sim(setup());
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    person(sim, "cop.e4p", {1500, 0, 0});
    sim.execute(cmd::EquipWeapon{g, true});
    set_behaviour(sim, g, GangsterBehaviour::CivilArmed);
    CHECK(run(sim, 3).shots_by(g) == 0);
    set_behaviour(sim, g, GangsterBehaviour::CivilUnarmed);
    CHECK(run(sim, 3).shots_by(g) == 0);
    CHECK_FALSE(sim.persons().find(g)->fleeing); // flight is the script's too
}

TEST_CASE("gangsters: ATTACKALL shoots civilians too; hostages are spared") {
    Simulation sim(setup());
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId hostage = person(sim, "", {300, 0, 0});
    const ObjectId civ = person(sim, "", {0, 1200, 0});
    behave(sim, hostage, cmd::BehaviourSetting::Behaviour, static_cast<float>(kBehaviourCivilianHostage));
    sturdy(sim, civ);
    set_behaviour(sim, g, GangsterBehaviour::AttackAll);
    const Seen seen = run(sim, 2);
    REQUIRE(seen.shots_by(g) > 0);
    CHECK(seen.shots.front().target == civ);
    CHECK(health(sim, hostage) == doctest::Approx(1000));
    CHECK_FALSE(sim.persons().find(hostage)->fleeing); // a hostage stays where it is
}

TEST_CASE("gangsters: FISTFIGHT goes for the police within reach") {
    Simulation sim(setup());
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId cop = person(sim, "cop.e4p", {800, 0, 0});
    const ObjectId far_cop = person(sim, "cop.e4p", {5000, 0, 0});
    set_behaviour(sim, g, GangsterBehaviour::FistFight);
    run(sim, 10); // 710 to walk at 110 a second, then the first blow
    CHECK(sim.aim_target(g) == cop);
    CHECK(health(sim, cop) < 1000);
    CHECK(health(sim, far_cop) == doctest::Approx(1000));
    CHECK(sim.equipment(g) == 0); // fists, no weapon
}

TEST_CASE("gangsters: a barricaded guard and police can exchange fire only in the same house") {
    auto options = setup();
    options.combat.instant_hits = false;
    options.combat.accuracy = 1;
    Simulation sim(options);
    const auto home = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "home", "", {}, 0, kNoPlayer});
    const auto guard = person(sim, "gangster.e4p", {-300, 0, 0});
    const auto cop = person(sim, "cop.e4p", {300, 0, 0});
    const auto outside = person(sim, "cop.e4p", {-100, 0, 0});
    for (auto id : {guard, cop, outside}) sturdy(sim, id);
    sim.execute(cmd::EnterHouse{guard, home});
    set_behaviour(sim, guard, GangsterBehaviour::GuardHostage);
    sim.execute(cmd::SetEquipment{guard, model::kEquipPistol});
    run(sim, .1f);
    REQUIRE(sim.world().mover(guard)->house == home);
    sim.execute(cmd::Shoot{outside, guard});
    CHECK(run(sim, 1).shots.empty());
    CHECK(sim.world().mover(outside)->actions.empty());
    sim.execute(cmd::EnterHouse{cop, home});
    run(sim, .1f);
    REQUIRE(sim.world().mover(cop)->house == home);
    sim.execute(cmd::Shoot{cop, guard});
    const auto seen = run(sim, 3);
    CHECK(seen.shots_by(guard) > 0);
    CHECK(seen.shots_by(cop) > 0);
    CHECK(health(sim, cop) < 1e6f);
    CHECK(health(sim, guard) < 1e6f);
    CHECK(health(sim, outside) == 1e6f);
    for (const auto& shot : seen.shots) {
        CHECK(shot.target != outside);
        CHECK(shot.hit != outside);
    }
}

TEST_CASE("gangsters: a guard holds its post and shoots only what comes near") {
    Simulation sim(setup());
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId far_cop = person(sim, "cop.e4p", {4000, 0, 0});
    set_behaviour(sim, g, GangsterBehaviour::GuardPassage);
    CHECK(run(sim, 3).shots_by(g) == 0);
    CHECK(length_xy(pos(sim, g)) < 50); // did not go for the far one
    const ObjectId near_cop = person(sim, "cop.e4p", {1200, 0, 0});
    sturdy(sim, near_cop);
    const Seen seen = run(sim, 3);
    REQUIRE(seen.shots_by(g) > 0);
    CHECK(seen.shots.front().target == near_cop);
    CHECK(health(sim, far_cop) == doctest::Approx(1000));
    CHECK(length_xy(pos(sim, g)) < 400);
}

TEST_CASE("gangsters: stones are thrown at the police, paced") {
    Simulation sim(setup());
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId cop = person(sim, "cop.e4p", {900, 0, 0});
    sturdy(sim, cop);
    set_behaviour(sim, g, GangsterBehaviour::ThrowStones);
    std::size_t thrown = 0;
    for (int i = 0; i < static_cast<int>(std::lround(9 / sim.dt())); ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            thrown += std::holds_alternative<event::ThingThrown>(e) ? 1 : 0;
        }
    }
    CHECK(thrown == 1);
    for (int i = 0; i < static_cast<int>(std::lround(3 / sim.dt())); ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            if (std::holds_alternative<event::ThingThrown>(e)) ++thrown;
        }
    }
    CHECK(thrown == 2);
    CHECK(sim.aim_target(g) == cop);
}

TEST_CASE("gangsters: civilians run from an attacking gangster and from shots, unless told not to") {
    Simulation sim(setup());
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId cop = person(sim, "cop.e4p", {1500, 0, 0});
    const ObjectId civ = person(sim, "", {-800, 0, 0});
    sturdy(sim, cop);
    SUBCASE("they flee") {
        set_behaviour(sim, g, GangsterBehaviour::AttackSquad);
        run(sim, 2);
        CHECK(sim.persons().find(civ)->fleeing);
    }
    SUBCASE("SetCivilsFleeRange(0) and no shots: they stay") {
        SimSetup s = setup();
        s.gangsters.shot_panic_range = 0;
        Simulation calm(s);
        const ObjectId g2 = person(calm, "gangster.e4p", {0, 0, 0});
        const ObjectId cop2 = person(calm, "cop.e4p", {1500, 0, 0});
        const ObjectId civ2 = person(calm, "", {-800, 0, 0});
        sturdy(calm, cop2);
        behave(calm, g2, cmd::BehaviourSetting::CivilsFleeRange, 0);
        set_behaviour(calm, g2, GangsterBehaviour::AttackSquad);
        REQUIRE(run(calm, 2).shots_by(g2) > 0);
        CHECK_FALSE(calm.persons().find(civ2)->fleeing);
    }
}

TEST_CASE("gangsters: off in the rules, behaviours are only stored") {
    SimSetup s = setup();
    s.gangsters.enabled = false;
    Simulation sim(s);
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    person(sim, "cop.e4p", {1500, 0, 0});
    set_behaviour(sim, g, GangsterBehaviour::AttackSquad);
    CHECK(run(sim, 3).shots_by(g) == 0);
    CHECK(sim.persons().find(g)->behaviour == 1);
}

TEST_CASE("active shooter: civilians first, victims are counted, events tell scripts") {
    Simulation sim(setup());
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId civ = person(sim, "", {1000, 0, 0});
    const ObjectId cop = person(sim, "cop.e4p", {-2500, 0, 0});
    sturdy(sim, cop);
    sim.execute(cmd::SetPersonValue{civ, PersonValue::Health, 1});
    sim.execute(cmd::SetCombat{g, CombatValue::Accuracy, 1, kNoObject});
    behave(sim, g, cmd::BehaviourSetting::ActiveShooter, 4000, true);
    REQUIRE(sim.is_active_shooter(g));
    CHECK(sim.persons().find(g)->role == PersonRole::Gangster);
    const Seen seen = run(sim, 3);
    CHECK(seen.event("ActiveShooterStarted"));
    REQUIRE(seen.shots_by(g) > 0);
    CHECK(seen.shots.front().target == civ);
    CHECK(sim.persons().find(civ)->injured);
    CHECK(seen.event("ActiveShooterVictim"));
    CHECK(sim.npc().shooter(g)->victims == 1);
    // Nobody else in sight but the policeman: it shoots at him.
    const Seen later = run(sim, 3);
    CHECK(sim.aim_target(g) == cop);
    CHECK(later.shots_by(g) > 0);
    SUBCASE("switched off") {
        behave(sim, g, cmd::BehaviourSetting::ActiveShooter, 0, false);
        CHECK_FALSE(sim.is_active_shooter(g));
        CHECK(run(sim, 1).event("ActiveShooterStopped"));
    }
    SUBCASE("down: it stops") {
        sim.execute(cmd::InjurePerson{g, InjuryReason::Shot});
        CHECK(run(sim, 1).event("ActiveShooterStopped"));
        CHECK_FALSE(sim.is_active_shooter(g));
    }
}

TEST_CASE("active shooter: outnumbered, it surrenders or holds out in cover") {
    Simulation sim(setup());
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    for (int i = 0; i < 3; ++i) {
        sturdy(sim, person(sim, "cop.e4p", {2000, -400.0f + 400.0f * static_cast<float>(i), 0}));
    }
    behave(sim, g, cmd::BehaviourSetting::ActiveShooter, 4000, true);
    SUBCASE("surrenders") {
        behave(sim, g, cmd::BehaviourSetting::ShooterSurrender, 0, true);
        const Seen seen = run(sim, 2);
        CHECK(seen.event("ActiveShooterSurrendered"));
        CHECK(sim.npc().shooter(g)->state == ActiveShooter::State::Surrendered);
        CHECK(sim.persons().find(g)->behaviour == static_cast<std::int32_t>(GangsterBehaviour::CivilUnarmed));
        CHECK(sim.equipment(g) == 0);
        CHECK(run(sim, 3).shots_by(g) == 0);
    }
    SUBCASE("fights to the end: runs for cover, then shoots whoever comes near") {
        const Seen seen = run(sim, 2);
        CHECK(seen.event("ActiveShooterCornered"));
        CHECK(sim.npc().shooter(g)->state == ActiveShooter::State::Holding);
        run(sim, 6);
        CHECK(pos(sim, g).x < -100); // away from the police at x 2000
        const ObjectId near = person(sim, "cop.e4p", pos(sim, g) + Vec3{800, 0, 0});
        sturdy(sim, near);
        CHECK(run(sim, 3).shots_by(g) > 0);
        CHECK(sim.aim_target(g) == near);
    }
}

TEST_CASE("crowds: members, leader, mood and its events") {
    Simulation sim(setup());
    const ObjectId a = person(sim, "", {0, 0, 0});
    const ObjectId b = person(sim, "", {200, 0, 0});
    const std::int32_t id = sim.next_crowd_id();
    crowd(sim, 0, cmd::CrowdOp::Create, a);
    REQUIRE(sim.npc().crowd(id));
    CHECK(sim.npc().crowd(id)->leader == a);
    crowd(sim, id, cmd::CrowdOp::Join, b);
    CHECK(sim.npc().crowd(id)->members.size() == 2);
    CHECK(sim.npc().crowd_of(b) == id);
    CHECK(sim.crowd_centre(id).has_value());
    crowd(sim, id, cmd::CrowdOp::SetMoodRate, kNoObject, 0.5f);
    const Seen seen = run(sim, 2.2f);
    CHECK(sim.npc().crowd(id)->mood == doctest::Approx(1.0f));
    CHECK(seen.event("CrowdMood"));
    crowd(sim, id, cmd::CrowdOp::SetLeader, b);
    CHECK(sim.npc().crowd(id)->leader == b);
    crowd(sim, id, cmd::CrowdOp::Leave, b);
    CHECK(sim.npc().crowd(id)->leader == a);
    crowd(sim, id, cmd::CrowdOp::Leave, a);
    CHECK_FALSE(sim.npc().crowd(id));
    CHECK(run(sim, 0.2f).event("CrowdEnded"));
    SUBCASE("only the game changes crowds") {
        const std::int32_t next = sim.next_crowd_id();
        sim.execute(CommandMessage{PlayerId{1}, cmd::SetCrowd{0, cmd::CrowdOp::Create, a, 0, 0, false, {}}});
        CHECK_FALSE(sim.npc().crowd(next));
    }
}

TEST_CASE("crowds: rioters, calming, recruiting and dispersing") {
    Simulation sim(setup());
    const ObjectId leader = person(sim, "", {0, 0, 0});
    std::vector<ObjectId> idle;
    for (int i = 0; i < 4; ++i) {
        idle.push_back(person(sim, "", {500.0f + 100.0f * static_cast<float>(i), 300, 0}));
    }
    const std::int32_t id = sim.next_crowd_id();
    crowd(sim, 0, cmd::CrowdOp::Create, leader);
    crowd(sim, id, cmd::CrowdOp::Recruit, kNoObject, 2000, 3);
    crowd(sim, id, cmd::CrowdOp::RecruitRiot, kNoObject, 0, static_cast<std::int32_t>(RiotKind::Stones));
    run(sim, 3);
    REQUIRE(sim.npc().crowd(id));
    CHECK(sim.npc().crowd(id)->members.size() == 3); // up to its size
    std::size_t stone_throwers = 0;
    for (const ObjectId m : sim.npc().crowd(id)->members) {
        const PersonState* p = sim.persons().find(m);
        stone_throwers += p->role == PersonRole::Gangster &&
                                  p->behaviour == static_cast<std::int32_t>(GangsterBehaviour::ThrowStones)
                              ? 1
                              : 0;
    }
    CHECK(stone_throwers == 2); // the recruits; the leader was made none
    crowd(sim, 0, cmd::CrowdOp::Rioter, leader, 0, static_cast<std::int32_t>(RiotKind::Fists));
    CHECK(sim.persons().find(leader)->behaviour == static_cast<std::int32_t>(GangsterBehaviour::FistFight));
    crowd(sim, 0, cmd::CrowdOp::Calm, leader);
    CHECK(sim.persons().find(leader)->role == PersonRole::Civilian);
    crowd(sim, id, cmd::CrowdOp::Disperse, kNoObject, 1000, 0, false, {0, 0, 0});
    CHECK_FALSE(sim.npc().crowd(id));
    CHECK(sim.persons().find(leader)->fleeing);
    CHECK(sim.persons().find(leader)->role == PersonRole::Civilian);
}

TEST_CASE("crowds: a brawl's fist fighters hit each other") {
    Simulation sim(setup());
    const ObjectId a = person(sim, "", {0, 0, 0});
    const ObjectId b = person(sim, "", {300, 0, 0});
    const std::int32_t id = sim.next_crowd_id();
    crowd(sim, 0, cmd::CrowdOp::Create, a);
    crowd(sim, id, cmd::CrowdOp::Join, b);
    crowd(sim, id, cmd::CrowdOp::Brawl, kNoObject, 0, 0, true);
    crowd(sim, 0, cmd::CrowdOp::Rioter, a, 0, static_cast<std::int32_t>(RiotKind::Fists));
    crowd(sim, 0, cmd::CrowdOp::Rioter, b, 0, static_cast<std::int32_t>(RiotKind::Fists));
    run(sim, 5);
    CHECK((health(sim, a) < 1000 || health(sim, b) < 1000));
}

namespace {

SimSetup freeplay_setup(const char* event, std::vector<std::pair<const char*, const char*>> params) {
    model::FreeplayParams fp;
    fp.seed = 7;
    fp.min_duration_between_events = 1000.0f; // one event
    fp.max_idle_duration = 0.5f;
    fp.global_event_frequency_factor = 1.0f;
    fp.rating.upper_limit_hard = 50.0f;
    model::FreeplayEventDef ev;
    ev.name = event;
    ev.enabled = true;
    ev.average_frequency = 2.0f;
    ev.worth = 100;
    for (const auto& [k, v] : params) {
        ev.params[k] = v;
    }
    fp.events.push_back(ev);
    SimSetup s = setup();
    s.freeplay = true;
    s.freeplay_params = fp;
    return s;
}

void wait_for_event(Simulation& sim) {
    for (int i = 0; i < 200 && sim.freeplay_events().empty(); ++i) {
        sim.tick();
    }
    REQUIRE(sim.freeplay_events().size() == 1);
}

} // namespace

TEST_CASE("gangsters: free play's running amok is an active shooter") {
    Simulation sim(freeplay_setup("EFPRunningAmok", {{"ReactionRange", "25"}, {"ShootRange", "20"},
                                                      {"Spread", "5"}, {"ShootPower", "250"},
                                                      {"ShotDuration", "1.0"}, {"SightAngle", "120"}}));
    for (int i = 0; i < 3; ++i) {
        person(sim, "", {400.0f * static_cast<float>(i), 0, 0});
    }
    sim.tick();
    wait_for_event(sim);
    const ObjectId gunman = sim.freeplay_events()[0].target;
    REQUIRE(gunman);
    CHECK(sim.is_active_shooter(gunman));
    CHECK(sim.npc().shooter(gunman)->radius == doctest::Approx(2500));
    CHECK(sim.npc().shooter(gunman)->sight_angle == doctest::Approx(120));
    CHECK(sim.world().combat(gunman).range == doctest::Approx(2000));
    CHECK(sim.persons().find(gunman)->role == PersonRole::Gangster);
}

TEST_CASE("gangsters: free play's punch fest is a brawl that ends with its crowd") {
    Simulation sim(freeplay_setup("EFPPunchFest", {{"InfectRadius", "2000"}, {"MinPunchFestSize", "3"},
                                                    {"MaxPunchFestSize", "3"}}));
    for (int i = 0; i < 5; ++i) {
        person(sim, "", {300.0f * static_cast<float>(i), 0, 0});
    }
    sim.tick();
    wait_for_event(sim);
    const ObjectId first = sim.freeplay_events()[0].target;
    const std::int32_t id = sim.npc().crowd_of(first);
    REQUIRE(id != 0);
    CHECK(sim.npc().crowd(id)->brawl);
    run(sim, 3);
    REQUIRE(sim.npc().crowd(id));
    CHECK(sim.npc().crowd(id)->members.size() == 3);
    crowd(sim, id, cmd::CrowdOp::Disperse, kNoObject, 1000, 0, false, {0, 0, 0});
    sim.tick();
    CHECK(sim.freeplay_events().empty()); // its crowd has gone: done
}

TEST_CASE("gangsters: a demonstration nobody joins stays open for a while and is then called off") {
    Simulation sim(freeplay_setup("EFPDemonstration", {{"MaxAttractRadius", "10"}, {"MaxDemonstrants", "5"}}));
    person(sim, "", {0, 0, 0}); // the only civilian: a leader without a crowd
    sim.tick();
    wait_for_event(sim);
    run(sim, 30);
    CHECK(sim.freeplay_events().size() == 1); // a lone leader is not over, and not done
    run(sim, 100);
    REQUIRE(!sim.freeplay_tasks().empty());
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed); // called off: nobody came
    CHECK(sim.freeplay_tasks().front().points == 0);
}

TEST_CASE("gangsters: a demonstration with a unit of ours near goes home after CalmDownTime, not at once") {
    Simulation sim(freeplay_setup("EFPDemonstration", {{"MaxAttractRadius", "25"},
                                                       {"MaxDemonstrants", "4"},
                                                       {"MaxMolCockTime", "1000"},
                                                       {"CalmDownTime", "60"}}));
    person(sim, "cop.e4p", {0, 0, 0});
    for (int i = 0; i < 4; ++i) {
        person(sim, "", {300.0f * static_cast<float>(i + 1), 0, 0});
    }
    sim.tick();
    wait_for_event(sim);
    run(sim, 20);
    CHECK(sim.freeplay_events().size() == 1); // the mood was 0 when the police stood there; they stay a minute
    run(sim, 80);
    REQUIRE(!sim.freeplay_tasks().empty());
    CHECK(sim.freeplay_tasks().front().state == TaskState::Complete); // calmed down and gone
}

TEST_CASE("sim freeplay: bank robbery and hostage demands share only the indoor standoff") {
    namespace vt = model::vehicle_type;
    enum class Outcome { Death, Foot, Removed, Interrupted, Timeout, Car, Intercept, LostCar, NoRoute };
    Outcome outcome = Outcome::Death;
    SUBCASE("death waits for cleanup and fails the robbery") {}
    SUBCASE("the bank robber escapes on foot") { outcome = Outcome::Foot; }
    SUBCASE("removing the suspect resolves the robbery") { outcome = Outcome::Removed; }
    SUBCASE("interrupted negotiation leaves the original deadline in force") { outcome = Outcome::Interrupted; }
    SUBCASE("timeout starts an attack and closes the call") { outcome = Outcome::Timeout; }
    SUBCASE("the stopped delivery car is taken over and escapes with the suspect") { outcome = Outcome::Car; }
    SUBCASE("interception stops the rifle and custody closes the task") { outcome = Outcome::Intercept; }
    SUBCASE("a missing delivery during boarding leaves a foot chase") { outcome = Outcome::LostCar; }
    SUBCASE("a missing exit leaves the police unit available") { outcome = Outcome::NoRoute; }
    const bool bank = outcome == Outcome::Death || outcome == Outcome::Foot || outcome == Outcome::Removed;
    auto options = freeplay_setup(bank ? "EFPBankRobbery" : "EFPHostageTaking",
                                  {{"MaxDistance", "20"}, {"TimeInBank", "2"}, {"TimeFlightCar", "2"}});
    auto& fp = *options.freeplay_params;
    fp.events.front().average_frequency = 100000;
    fp.initial_event_wait_duration = 0;
    fp.event_scores[bank ? "BankRobbery" : "HostageTaking"] = 70;
    fp.cleanup.wait_min = 2;
    options.units["home"].doors = {{{200, 0, 0}, model::DoorUse::None, true, {}, {}, 1}};
    options.units["walker"].label = "Civil Man 01";
    options.compat.lists["house_robbers"] = {"civil man 01"};
    options.units["delivery"].type = vt::kPoliceGetaway;
    options.units["heli"].type = vt::kPoliceHeli;
    options.units["heli"].mover_class = model::MoverClass::Airplane;
    if (outcome == Outcome::Intercept) options.units["delivery"].children.emplace_back().name = "Rifle";
    auto map = test::flat_map();
    for (const auto* name : {"EscapePath1", "carEscapePath1", "CarEscapePath2"}) {
        if (outcome == Outcome::NoRoute && !map.entities.empty()) break;
        auto& path = map.entities.emplace_back();
        path.kind = model::MapEntityKind::Path;
        path.name = name;
        const float y = map.entities.size() == 2 ? 1500.f : 0.f;
        path.points = {{250, y, 0}, {1600, y, 0}};
    }
    Simulation sim(map, options);
    const auto& w = sim.world();
    auto house = w.next_id();
    sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "home", bank ? "bank01" : "hostages", {}, 0, kNoPlayer});
    const auto resident = person(sim, "", {-100, 0, 0});
    sim.execute(cmd::SetPersonBehaviour{resident, cmd::BehaviourSetting::EnteredHouse, 0, false, {}, house});
    if (!bank) {
        const auto other = person(sim, "", {0, 50, 0});
        sim.execute(cmd::SetPersonBehaviour{other, cmd::BehaviourSetting::EnteredHouse, 0, false, {}, house});
    }
    const auto bystander = person(sim, "", {400, 200, 0});
    run(sim, 1);
    CHECK(w.mover(bystander)->actions.empty());
    const auto guard = person(sim, "walker", {550, 0, 0});
    if (bank) {
        run(sim, 1);
        CHECK(w.mover(guard)->actions.empty());
        behave(sim, resident, cmd::BehaviourSetting::EnteredHouse, 0);
        sim.execute(cmd::Remove{house});
        house = w.next_id();
        sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "home", "Bank", {}, 0, kNoPlayer});
        sim.execute(cmd::SetPersonBehaviour{resident, cmd::BehaviourSetting::EnteredHouse, 0, false, {}, house});
    }
    sim.tick();
    CHECK(sim.freeplay_tasks().empty());
    wait_for_event(sim);
    sim.execute(cmd::SetEventFrequency{0});
    REQUIRE(sim.freeplay_events().front().target == guard);
    CHECK(w.mover(guard)->house == house);
    CHECK(sim.persons().find(resident)->behaviour == kBehaviourCivilianHostage);
    CHECK(((sim.object_flags(house) & 1024) != 0) == !bank);
    if (bank) {
        if (outcome == Outcome::Death) {
            sim.execute(cmd::KillPerson{guard, InjuryReason::Shot});
            run(sim, 1);
            CHECK_FALSE(sim.freeplay_events().empty());
            run(sim, 2);
            CHECK_FALSE(w.exists(guard));
        }
        if (outcome == Outcome::Foot) {
            run(sim, 1);
            CHECK(sim.persons().find(resident)->behaviour == kBehaviourCivilianHostage);
            run(sim, 2);
            REQUIRE(w.exists(guard));
            CHECK(w.mover(guard)->object_path == 0);
            CHECK(sim.persons().find(resident)->behaviour == 0);
            CHECK(sim.persons().find(guard)->behaviour == static_cast<int>(GangsterBehaviour::AttackSquad));
            run(sim, 30);
            CHECK_FALSE(w.exists(guard));
        }
        if (outcome == Outcome::Removed) {
            sim.execute(cmd::Remove{guard});
            sim.tick();
            CHECK(sim.freeplay_events().empty());
            CHECK(sim.persons().find(resident)->behaviour == 0);
            // Gone without having been arrested counts as got away.
            CHECK(sim.money() == -70);
            CHECK(sim.freeplay_score() == -100);
            return;
        }
    } else {
        const auto officer = person(sim, "cop.e4p", {0, 220, 0});
        cmd::PushOrder talk;
        talk.kind = OrderKind::Negotiate;
        talk.object = officer;
        talk.target = house;
        sim.execute(talk);
        run(sim, 4);
        REQUIRE_FALSE(sim.freeplay_events().empty());
        const auto demanded = [&] {
            return std::ranges::any_of(sim.messages(), [](const auto& msg) { return msg.text == "ID_FLIGHT_CAR"; });
        };
        CHECK_FALSE(demanded());
        if (outcome == Outcome::Interrupted) {
            sim.execute(cmd::ClearActions{officer});
            run(sim, 10);
            CHECK_FALSE(demanded());
            CHECK_FALSE(sim.freeplay_events().empty());
            return;
        }
        for (int i = 0; i < 150 && !demanded(); ++i) sim.tick();
        REQUIRE(demanded());
        if (outcome == Outcome::Timeout) {
            run(sim, 1);
            CHECK_FALSE(sim.freeplay_events().empty());
            CHECK(run(sim, 4).shots_by(guard) > 0);
        } else {
            sim.execute(cmd::Remove{officer});
            const auto car = w.next_id();
            sim.execute(cmd::Spawn{ObjectKind::Vehicle, "delivery", "", {1750, 0, 0}, 0, PlayerId{1}});
            sim.execute(cmd::SetCommandable{car, true});
            sim.tick();
            CHECK(sim.vehicle_type(car) == vt::kPoliceGetaway);
            sim.execute(cmd::SetPosition{car, {700, 0, 0}});
            sim.execute(cmd::MoveTo{car, {1600, 0, 0}});
            sim.tick();
            CHECK(sim.vehicle_type(car) == vt::kPoliceGetaway);
            sim.execute(cmd::ClearActions{car});
            for (int i = 0; i < 10 && sim.vehicle_type(car) == vt::kPoliceGetaway; ++i) sim.tick();
            if (outcome == Outcome::NoRoute) {
                CHECK(sim.vehicle_type(car) == vt::kPoliceGetaway);
                CHECK(sim.is_player_unit(car));
                CHECK(sim.persons().find(resident)->behaviour == kBehaviourCivilianHostage);
                return;
            }
            REQUIRE(sim.vehicle_type(car) == vt::kGangsterGetaway);
            CHECK_FALSE(sim.is_player_unit(car));
            CHECK(w.mover(car)->max_passengers == 1);
            CHECK(sim.persons().find(resident)->behaviour == 0);
            CHECK((sim.object_flags(house) & 1024) == 0);
            if (outcome == Outcome::LostCar) {
                sim.execute(cmd::Remove{car});
                sim.tick();
                REQUIRE(w.mover(guard));
                CHECK(w.mover(guard)->object_path == 0);
                run(sim, 30);
                CHECK_FALSE(w.exists(guard));
                CHECK(sim.freeplay_events().empty());
                CHECK(sim.money() == -70);
                return;
            }
            for (int i = 0; i < 250 && w.mover(car) && w.mover(car)->object_path < 0; ++i) sim.tick();
            REQUIRE(w.mover(car));
            REQUIRE(w.mover(guard));
            REQUIRE(w.mover(guard)->vehicle == car);
            CHECK(w.mover(car)->object_path == 2);
            CHECK(sim.freeplay_events().size() == 1);
            if (outcome == Outcome::Intercept) {
                CHECK(w.combat(car).has_rifle);
                CHECK(w.combat(car).auto_shoot);
                const auto heli = w.next_id();
                sim.execute(cmd::Spawn{ObjectKind::Vehicle, "heli", "", {400, 0, 0}, 0, kHostPlayer});
                sim.execute(cmd::WaterAirAction{heli, WaterAirKind::HeliFollow, car, 0, ActionInsert::NewList});
                for (int i = 0; i < 80 && w.mover(guard) && w.mover(guard)->vehicle; ++i) sim.tick();
                REQUIRE(w.mover(guard));
                REQUIRE_FALSE(w.mover(guard)->vehicle);
                CHECK_FALSE(w.combat(car).auto_shoot);
                CHECK(sim.freeplay_score() == 0);
                const auto cop = person(sim, "cop.e4p", pos(sim, guard));
                sim.execute(cmd::Arrest{cop, guard, false, ActionInsert::NewList});
                for (int i = 0; i < 120 && !sim.persons().find(guard)->arrested; ++i) sim.tick();
                REQUIRE(sim.persons().find(guard)->arrested);
                sim.tick();
                sim.execute(cmd::Remove{guard});
                sim.tick();
                CHECK(sim.freeplay_events().empty());
                CHECK(sim.freeplay_score() == 100);
                CHECK(sim.money() == 70);
                return;
            }
            CHECK_FALSE(w.combat(car).has_rifle);
            run(sim, 25);
            CHECK_FALSE(w.exists(car));
            CHECK_FALSE(w.exists(guard));
        }
    }
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == -100);
    CHECK(sim.money() == -70);
}

TEST_CASE("sim freeplay: hostage taking waits for entry and releases every resident") {
    auto options = freeplay_setup("EFPHostageTaking", {{"MaxDistance", "20"}});
    options.freeplay_params->events.front().average_frequency = 100000;
    options.freeplay_params->initial_event_wait_duration = 0;
    options.units["home"].doors = {{{200, 0, 0}, model::DoorUse::None, true, {}, {}, 1}};
    Simulation sim(options);
    const auto home = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "home", "hostages", {}, 0, kNoPlayer});
    const auto a = person(sim, "", {-100, 0, 0});
    const auto b = person(sim, "", {0, 50, 0});
    const auto guard = person(sim, "", {550, 0, 0});
    for (const auto id : {a, b})
        sim.execute(cmd::SetPersonBehaviour{id, cmd::BehaviourSetting::EnteredHouse, 0, false, {}, home});
    behave(sim, a, cmd::BehaviourSetting::Behaviour, 1);
    bool interrupted = false, unavailable = false, fatal = false;
    SUBCASE("guard stopped") {}
    SUBCASE("a victim dies") { fatal = true; }
    SUBCASE("a script replaces the approach") { interrupted = true; }
    SUBCASE("one ordinary resident is insufficient") {
        behave(sim, b, cmd::BehaviourSetting::EnteredHouse, 0);
        unavailable = true;
    }
    SUBCASE("locked house") {
        sim.execute(cmd::SetHouseState{home, 1, false, true});
        unavailable = true;
    }
    SUBCASE("strict range in metres") {
        sim.execute(cmd::SetPosition{guard, {1000, 0, 0}});
        unavailable = true;
    }
    sim.tick();
    CHECK(sim.freeplay_tasks().empty());
    CHECK(sim.persons().find(guard)->role == PersonRole::Civilian);
    CHECK(sim.persons().find(a)->behaviour == 1);
    if (unavailable) {
        run(sim, 2);
        CHECK(sim.world().mover(guard)->actions.empty());
        CHECK(sim.freeplay_tasks().empty());
        return;
    }
    REQUIRE_FALSE(sim.world().mover(guard)->actions.empty());
    sim.execute(cmd::SetEventFrequency{0});
    if (interrupted) {
        sim.execute(cmd::Wait{guard, 10, ActionInsert::NewList});
        run(sim, 2);
        CHECK(sim.freeplay_tasks().empty());
        CHECK(sim.persons().find(a)->behaviour == 1);
        REQUIRE_FALSE(sim.world().mover(guard)->actions.empty());
        CHECK(sim.world().mover(guard)->actions.front().type == Action::Type::Wait);
        return;
    }
    wait_for_event(sim);
    CHECK(sim.freeplay_events().front().target == guard);
    CHECK(sim.freeplay_events().front().position == pos(sim, home));
    CHECK(sim.world().mover(guard)->house == home);
    CHECK(sim.equipment(guard) == model::kEquipPistol);
    CHECK(sim.persons().find(guard)->behaviour == static_cast<int>(GangsterBehaviour::GuardHostage));
    CHECK((sim.object_flags(home) & 1024) != 0);
    for (auto id : {a, b}) CHECK(sim.persons().find(id)->behaviour == kBehaviourCivilianHostage);
    sim.execute(cmd::KillPerson{fatal ? b : guard, InjuryReason::Shot});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_tasks().front().state == (fatal ? TaskState::Failed : TaskState::Complete));
    CHECK((sim.object_flags(home) & 1024) == 0);
    CHECK(sim.persons().find(a)->behaviour == 1);
    if (!fatal) CHECK(sim.persons().find(b)->behaviour == 0);
}

TEST_CASE("sim freeplay: a street pair cannot trigger a barricaded suspect with autonomous AI off") {
    auto options = freeplay_setup("EFPHostageTaking", {});
    options.freeplay_params->events.front().average_frequency = 100000;
    options.freeplay_params->initial_event_wait_duration = 0;
    options.gangsters.enabled = false;
    Simulation sim(options);
    person(sim, "", {});
    person(sim, "", {100, 0, 0});
    run(sim, 1);
    CHECK(sim.freeplay_tasks().empty());
}

TEST_CASE("sim freeplay: rabid dog picks an animal near a civilian and resolves when injured") {
    SimSetup s = freeplay_setup("EFPRabidDog", {{"MaxDistance", "50"}, {"Resistance", "10000"}});
    model::UnitPrototype dog_proto;
    dog_proto.person = model::PersonPrototype{};
    dog_proto.person->role = 5; // Animal
    s.units["dog.e4p"] = dog_proto;
    Simulation sim(std::move(s));
    const ObjectId dog = person(sim, "dog.e4p", {0, 0, 0});
    const ObjectId civ = person(sim, "", {200, 0, 0});
    wait_for_event(sim);
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == dog);
    CHECK(sim.persons().find(dog)->role == PersonRole::Animal);
    CHECK(sim.persons().find(civ)->role == PersonRole::Civilian);
    const Mover* m = sim.world().mover(dog);
    REQUIRE(m != nullptr);
    CHECK(!m->actions.empty());
    CHECK(m->actions.front().type == Action::Type::FistFight);
    sim.execute(cmd::InjurePerson{dog, InjuryReason::Shot});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
}

TEST_CASE("sim freeplay: demonstration uses demotarget/demoarea pairs and escalates all members") {
    auto map = test::flat_map();
    auto& area = map.entities.emplace_back();
    area.kind = model::MapEntityKind::VirtualObject;
    area.name = "demoarea_plaza";
    area.area.emplace().points = {{350, -50, 0}, {450, -50, 0}, {450, 50, 0}, {350, 50, 0}};
    // MaxDistance 2 is 200 units: only the first civilian is near the demo target.
    Simulation sim(map, freeplay_setup("EFPDemonstration", {{"MaxDistance", "2"},
                                                            {"MaxAttractRadius", "25"},
                                                            {"MaxDemonstrants", "4"},
                                                            {"MaxMolCockTime", "2"},
                                                            {"CalmDownTime", "60"}}));
    sim.execute(cmd::Spawn{ObjectKind::Object, "", "demotarget_plaza", {0, 0, 0}, 0, kNoPlayer});
    const ObjectId near_civ = person(sim, "", {100, 0, 0});
    person(sim, "", {420, 0, 0});
    person(sim, "", {440, 0, 0});
    const ObjectId far_civ = person(sim, "", {50000, 0, 0});
    wait_for_event(sim);
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == near_civ);
    CHECK(sim.freeplay_events().front().target != far_civ);
    CHECK(sim.freeplay_events().front().position.x == doctest::Approx(400));
    CHECK(sim.freeplay_events().front().position.y == doctest::Approx(0));
    run(sim, 5);
    CHECK(sim.persons().find(near_civ)->role == PersonRole::Gangster);
}

TEST_CASE("sim freeplay: demonstration equips banners, plays curse animation, and emits crowd chants") {
    Simulation sim(freeplay_setup("EFPDemonstration", {{"MaxAttractRadius", "25"},
                                                       {"MaxDemonstrants", "8"},
                                                       {"MaxMolCockTime", "100"},
                                                       {"CalmDownTime", "2"}}));
    std::vector<ObjectId> civs;
    for (int i = 0; i < 8; ++i) {
        civs.push_back(person(sim, "", {50.0f * static_cast<float>(i), 0, 0}));
    }
    wait_for_event(sim);
    run(sim, 6);

    constexpr std::uint32_t kDemoSigns =
        model::kEquipDemoSign01 | model::kEquipDemoSign02 | model::kEquipDemoSign03;
    int sign_count = 0;
    int curse_count = 0;
    bool has_sign_01 = false;
    bool has_sign_02 = false;
    bool has_sign_03 = false;
    for (const ObjectId id : civs) {
        const Mover* m = sim.world().mover(id);
        REQUIRE(m != nullptr);
        if ((m->equipment & kDemoSigns) != 0) {
            ++sign_count;
        }
        if (m->equipment == model::kEquipDemoSign01) {
            has_sign_01 = true;
        }
        if (m->equipment == model::kEquipDemoSign02) {
            has_sign_02 = true;
        }
        if (m->equipment == model::kEquipDemoSign03) {
            has_sign_03 = true;
        }
        if (m->animation != 0 && sim.animation_name(m->animation) == "curse") {
            ++curse_count;
        }
    }
    CHECK(sign_count == 8); // every empty-handed demonstrator carries one
    CHECK(has_sign_01);
    CHECK(has_sign_02);
    CHECK(has_sign_03);
    CHECK(curse_count >= 1);

    const bool has_crowd_sound = std::any_of(sim.sounds().begin(), sim.sounds().end(), [](const ScriptSound& s) {
        return s.positional &&
               (s.path == "mod:Audio/FX/misc/crowd01.wav" || s.path == "mod:Audio/FX/misc/crowd02.wav");
    });
    CHECK(has_crowd_sound);

    // Police arrive: demonstration calms down, disperses, and clears banners/curse animation.
    person(sim, "cop.e4p", {0, 0, 0});
    run(sim, 5);
    CHECK(sim.freeplay_events().empty());
    for (const ObjectId id : civs) {
        const Mover* m = sim.world().mover(id);
        REQUIRE(m != nullptr);
        CHECK((m->equipment & kDemoSigns) == 0);
        if (m->animation != 0) {
            CHECK(sim.animation_name(m->animation) != "curse");
        }
    }
}
