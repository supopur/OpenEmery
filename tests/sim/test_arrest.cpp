// Arrests and fist fights (docs/sim.md, "Arrests and fights"): the arrest as a timed action, where
// the led person stands, resisting (shove, fight, flee), fist fights that are fought back and
// given up, and the struggle phases in the snapshot.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <set>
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

const PersonState& state(const Simulation& sim, ObjectId id) {
    const PersonState* p = sim.persons().find(id);
    REQUIRE(p);
    return *p;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

// Script events (OEEvent) raised so far, collected tick by tick.
struct Seen {
    std::uint64_t last = 0;
    std::vector<RecentEventEntry> events;

    void take(const Simulation& sim) {
        for (const RecentEventEntry& e : sim.world().events().view()->recent) {
            if (e.seq > last) {
                events.push_back(e);
                last = e.seq;
            }
        }
    }
    int count(const char* name) const {
        int n = 0;
        for (const auto& e : events) {
            n += e.event == name ? 1 : 0;
        }
        return n;
    }
    // The `user` value (outcome, reason) of the first event of this name; -1 if none.
    std::int32_t user(const char* name) const {
        for (const auto& e : events) {
            if (e.event == name) {
                return e.user;
            }
        }
        return -1;
    }
};

// Ticks until `done` holds or the time is up; returns the seconds it took (< 0: never).
template <class F> float run_until(Simulation& sim, Seen& seen, float seconds, F done) {
    const auto ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        seen.take(sim);
        if (done()) {
            return static_cast<float>(i + 1) * sim.dt();
        }
    }
    return -1;
}

void run(Simulation& sim, Seen& seen, float seconds) {
    run_until(sim, seen, seconds, [] { return false; });
}

// Where `id` stands in the frame of `officer` (x forward, y to the left).
Vec3 local(const Simulation& sim, ObjectId officer, ObjectId id) {
    const float h = sim.world().mover(officer)->heading;
    const Vec3 d = pos(sim, id) - pos(sim, officer);
    return {d.x * std::cos(h) + d.y * std::sin(h), -d.x * std::sin(h) + d.y * std::cos(h), 0};
}

void outcome(Simulation& sim, ObjectId suspect, ArrestOutcome o) {
    sim.execute(cmd::SetArrestValue{suspect, ArrestValue::NextOutcome, static_cast<float>(o)});
}

} // namespace

TEST_CASE("arrest: walks up, takes hold for the arrest clip, then leads the suspect in front") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId cop = person(sim, "cop.e4p", {0, 0, 0});
    const ObjectId crook = person(sim, "", {800, 0, 0});
    Seen seen;
    sim.execute(cmd::Arrest{cop, crook, false, ActionInsert::NewList});
    CHECK(sim.arresting_officer(crook) == cop); // on the way

    // Taking hold: the officer stands, the suspect is held and cannot walk off.
    REQUIRE(run_until(sim, seen, 10, [&] { return state(sim, crook).arrest_by == cop; }) > 0);
    CHECK(seen.count("ArrestStarted") == 1);
    ObjectId partner;
    CHECK(sim.struggle_of(cop, &partner) == Struggle::Arresting);
    CHECK(partner == crook);
    CHECK(sim.struggle_of(crook, &partner) == Struggle::BeingArrested);
    CHECK(partner == cop);
    CHECK(sim.arresting_officer(crook) == cop);
    CHECK_FALSE(state(sim, cop).leading);

    // As long as the `arrest` clip (ArrestRules::take_hold_time).
    const float hold = run_until(sim, seen, 5, [&] { return state(sim, cop).leading == crook; });
    CHECK(hold == doctest::Approx(s.arrest.take_hold_time).epsilon(0.15));
    CHECK(seen.count("Arrested") == 1);
    CHECK(seen.count("ArrestResisted") == 0);
    CHECK(state(sim, crook).arrested);
    CHECK_FALSE(state(sim, crook).arrest_by);
    CHECK(sim.arresting_officer(crook) == kNoObject); // led now
    CHECK(sim.struggle_of(cop) == Struggle::Leading);
    CHECK(sim.struggle_of(crook) == Struggle::Led);

    // Held between the officer's hands: in front, a little to its right, facing the same way.
    Vec3 at = local(sim, cop, crook);
    CHECK(at.x == doctest::Approx(s.arrest.hold_forward).epsilon(0.05));
    CHECK(std::abs(at.y - s.arrest.hold_side) < 2.0f);

    // It keeps that place when the officer walks and turns.
    sim.execute(cmd::MoveTo{cop, {400, 500, 0}});
    run(sim, seen, 12);
    REQUIRE(sim.world().mover(cop)->actions.empty());
    at = local(sim, cop, crook);
    CHECK(at.x == doctest::Approx(s.arrest.hold_forward).epsilon(0.05));
    CHECK(std::abs(at.y - s.arrest.hold_side) < 2.0f);
    CHECK(sim.world().rotation(sim.world().slot(crook)).m[0][1] ==
          doctest::Approx(sim.world().rotation(sim.world().slot(cop)).m[0][1]));
    CHECK(sim.world().mover(crook)->speed == 0);

    // The snapshot tells the views.
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(cop));
    REQUIRE(snap.find(crook));
    CHECK(snap.find(cop)->struggle == static_cast<std::uint8_t>(Struggle::Leading));
    CHECK(snap.find(cop)->partner == crook);
    CHECK(snap.find(crook)->struggle == static_cast<std::uint8_t>(Struggle::Led));
    CHECK(snap.find(crook)->partner == cop);
}

TEST_CASE("arrest: without a resistance, or under the legacy rules, it always succeeds") {
    for (const bool legacy : {false, true}) {
        CAPTURE(legacy);
        SimSetup s = setup();
        if (legacy) {
            s.arrest = ArrestRules::legacy();
        }
        Simulation sim(s);
        const ObjectId cop = person(sim, "cop.e4p", {0, 0, 0});
        const ObjectId crook = person(sim, "gangster.e4p", {300, 0, 0});
        if (legacy) { // the legacy rules ignore it
            sim.execute(cmd::SetArrestValue{crook, ArrestValue::ResistChance, 1});
        }
        Seen seen;
        // The legacy `fight` flag of PushActionArrest does not make it resist.
        sim.execute(cmd::Arrest{cop, crook, false, ActionInsert::NewList, true});
        CHECK(run_until(sim, seen, 8, [&] { return state(sim, cop).leading == crook; }) > 0);
        CHECK(seen.count("ArrestResisted") == 0);
        CHECK(seen.count("Arrested") == 1);
    }
}

TEST_CASE("arrest: a resistance is rolled, and only the game sets it") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId cop = person(sim, "cop.e4p", {0, 0, 0});
    const ObjectId crook = person(sim, "gangster.e4p", {300, 0, 0});
    sim.execute(CommandMessage{PlayerId{1}, cmd::SetArrestValue{crook, ArrestValue::ResistChance, 1}});
    CHECK(state(sim, crook).resist_chance == 0);
    sim.execute(cmd::SetArrestValue{crook, ArrestValue::ResistChance, 1});
    sim.execute(cmd::SetArrestValue{crook, ArrestValue::ResistModes, static_cast<float>(kResistShove)});
    CHECK(state(sim, crook).resist_chance == 1);
    CHECK(state(sim, crook).resist_modes == kResistShove);
    Seen seen;
    sim.execute(cmd::Arrest{cop, crook, false, ActionInsert::NewList});
    run(sim, seen, 4);
    CHECK(seen.user("ArrestResisted") == static_cast<std::int32_t>(ArrestOutcome::Shove));
    CHECK_FALSE(state(sim, cop).leading);
}

TEST_CASE("arrest: a suspect that shoves the officer off") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId cop = person(sim, "cop.e4p", {0, 0, 0});
    const ObjectId crook = person(sim, "gangster.e4p", {100, 0, 0});
    outcome(sim, crook, ArrestOutcome::Shove);
    Seen seen;
    sim.execute(cmd::Arrest{cop, crook, false, ActionInsert::NewList});
    REQUIRE(run_until(sim, seen, 3, [&] { return sim.struggle_of(cop) == Struggle::Shoved; }) > 0);
    const float before = distance_xy(pos(sim, cop), pos(sim, crook));
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.find(cop)->struggle == static_cast<std::uint8_t>(Struggle::Shoved));
    CHECK(snap.find(crook)->struggle == static_cast<std::uint8_t>(Struggle::Shoving));
    CHECK(snap.find(crook)->partner == cop);

    run(sim, seen, 2);
    CHECK(seen.user("ArrestResisted") == static_cast<std::int32_t>(ArrestOutcome::Shove));
    CHECK(seen.user("ArrestFailed") == static_cast<std::int32_t>(ArrestFail::Shoved));
    CHECK(seen.count("ArrestStarted") == 0);
    CHECK(sim.world().mover(cop)->actions.empty());
    CHECK_FALSE(state(sim, cop).leading);
    CHECK_FALSE(state(sim, crook).arrest_by);
    CHECK(distance_xy(pos(sim, cop), pos(sim, crook)) > before + 0.5f * s.arrest.shove_distance);

    // The roll is used up: the next try succeeds (no resistance was set).
    sim.execute(cmd::Arrest{cop, crook, false, ActionInsert::NewList});
    CHECK(run_until(sim, seen, 6, [&] { return state(sim, cop).leading == crook; }) > 0);
}

TEST_CASE("arrest: a suspect that fights is beaten until it gives up, then arrested") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId cop = person(sim, "cop.e4p", {0, 0, 0});
    const ObjectId crook = person(sim, "gangster.e4p", {120, 0, 0});
    // One hit takes it below half its health.
    sim.execute(cmd::SetPersonValue{crook, PersonValue::Health, 0.5f * state(sim, crook).max_health + 10});
    outcome(sim, crook, ArrestOutcome::Fight);
    Seen seen;
    sim.execute(cmd::Arrest{cop, crook, false, ActionInsert::NewList});
    std::set<Struggle> cop_did;
    const float t = run_until(sim, seen, 12, [&] {
        cop_did.insert(sim.struggle_of(cop));
        return state(sim, cop).leading == crook;
    });
    CHECK(t > 0);
    CHECK(seen.user("ArrestResisted") == static_cast<std::int32_t>(ArrestOutcome::Fight));
    CHECK(seen.count("GaveUp") == 1);
    CHECK(seen.count("Arrested") == 1);
    CHECK(seen.count("ArrestFailed") == 0);
    CHECK(cop_did.count(Struggle::FistStrike) == 1);
    CHECK(cop_did.count(Struggle::Arresting) == 1);
    CHECK(state(sim, crook).arrested);
    CHECK(state(sim, crook).gave_up == 0); // held now
    CHECK_FALSE(state(sim, crook).injured);
}

TEST_CASE("arrest: a suspect that flees is followed and caught where it stops, or escapes") {
    for (const bool escapes : {false, true}) {
        CAPTURE(escapes);
        SimSetup s = setup();
        s.arrest.flee_range = 700;
        if (escapes) {
            s.arrest.chase_run_factor = 1; // the officer only walks: the suspect gets away
            s.arrest.lose_range = 300;
        }
        Simulation sim(s);
        const ObjectId cop = person(sim, "cop.e4p", {0, 0, 0});
        const ObjectId crook = person(sim, "gangster.e4p", {100, 0, 0});
        outcome(sim, crook, ArrestOutcome::Flee);
        Seen seen;
        sim.execute(cmd::Arrest{cop, crook, false, ActionInsert::NewList});
        float farthest = 0;
        run_until(sim, seen, 30, [&] {
            farthest = std::max(farthest, distance_xy(pos(sim, cop), pos(sim, crook)));
            return state(sim, cop).leading == crook || seen.count("ArrestFailed") > 0;
        });
        CHECK(seen.user("ArrestResisted") == static_cast<std::int32_t>(ArrestOutcome::Flee));
        CHECK(farthest > 200); // it ran (it stood 100 away)
        if (escapes) {
            CHECK(seen.user("ArrestFailed") == static_cast<std::int32_t>(ArrestFail::Escaped));
            CHECK_FALSE(state(sim, cop).leading);
        } else {
            CHECK(state(sim, cop).leading == crook);
            CHECK(seen.count("ArrestFailed") == 0);
        }
    }
}

TEST_CASE("arrest: a faster officer closes the gap before a long flight ends") {
    Simulation sim(setup());
    const ObjectId cop = person(sim, "cop.e4p", {0, 0, 0});
    const ObjectId crook = person(sim, "gangster.e4p", {300, 0, 0});
    sim.execute(cmd::Flee{crook, {0, 0, 0}, 8000, ActionInsert::NewList});
    sim.execute(cmd::Arrest{cop, crook, false, ActionInsert::NewList});
    Seen seen;
    const auto elapsed = run_until(sim, seen, 15, [&] { return state(sim, cop).leading == crook; });
    CHECK(elapsed > 0);
    CHECK(pos(sim, crook).x > 500);
    CHECK(seen.count("Arrested") == 1);
}

TEST_CASE("arrest: a hurt officer lets go of the suspect it is taking hold of") {
    SimSetup s = setup();
    s.arrest.take_hold_time = 3;
    Simulation sim(s);
    const ObjectId cop = person(sim, "cop.e4p", {0, 0, 0});
    const ObjectId crook = person(sim, "", {100, 0, 0});
    Seen seen;
    sim.execute(cmd::Arrest{cop, crook, false, ActionInsert::NewList});
    REQUIRE(run_until(sim, seen, 3, [&] { return state(sim, crook).arrest_by == cop; }) > 0);
    sim.execute(cmd::InjurePerson{cop, InjuryReason::Shot});
    run(sim, seen, 1);
    CHECK(seen.user("ArrestFailed") == static_cast<std::int32_t>(ArrestFail::OfficerDown));
    CHECK_FALSE(state(sim, crook).arrest_by);
    CHECK_FALSE(state(sim, crook).led_by);
    CHECK(sim.struggle_of(crook) == Struggle::None);
}

TEST_CASE("arrest: an elevated officer holds the target at its height, not on the ground") {
    SimSetup s = setup();
    s.arrest.take_hold_time = 0.5f;
    Simulation sim(s);
    const ObjectId firefighter = person(sim, "cop.e4p", {0, 0, 350});
    const ObjectId cat = person(sim, "", {20, 0, 350});
    Seen seen;
    sim.execute(cmd::Arrest{firefighter, cat, false, ActionInsert::NewList});
    run(sim, seen, 1);
    REQUIRE(state(sim, firefighter).leading == cat);
    CHECK(sim.world().position(sim.world().slot(cat)).z == doctest::Approx(350.0f));
    sim.execute(cmd::SetPosition{firefighter, {0, 0, 200}});
    sim.tick();
    CHECK(sim.world().position(sim.world().slot(cat)).z == doctest::Approx(200.0f));
}

TEST_CASE("fists: a gangster hit by another fights back; the beaten one gives up") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "gangster.e4p", {200, 0, 0});
    sim.execute(cmd::SetPersonValue{b, PersonValue::Health, 700}); // b loses
    Seen seen;
    sim.execute(cmd::FistFight{a, b, false, ActionInsert::NewList});

    // b answers the first hit, facing a; the views see who strikes and who is hit.
    bool hit_seen = false;
    auto look = [&] {
        Snapshot snap;
        sim.write_snapshot(snap);
        const ObjectState* sa = snap.find(a);
        const ObjectState* sb = snap.find(b);
        if (sa && sb && sa->struggle == static_cast<std::uint8_t>(Struggle::FistStrike) &&
            sb->struggle == static_cast<std::uint8_t>(Struggle::FistHit) && sb->partner == a) {
            hit_seen = true;
        }
    };
    REQUIRE(run_until(sim, seen, 5, [&] {
                look();
                const Mover* mb = sim.world().mover(b);
                return !mb->actions.empty() && mb->actions.front().type == Action::Type::FistFight;
            }) > 0);
    CHECK(sim.world().mover(b)->actions.front().other == a);

    // b is beaten below half its health and gives up; a stops (its rounds may end first).
    run_until(sim, seen, 20, [&] {
        look();
        return state(sim, b).gave_up > 0;
    });
    CHECK(seen.count("GaveUp") == 1);
    CHECK(state(sim, b).beaten_by == a);
    CHECK(sim.struggle_of(b) == Struggle::GaveUp);
    CHECK(sim.world().mover(b)->actions.empty());
    // A person that gave up cannot be ordered about until it is over.
    sim.execute(cmd::MoveTo{b, {900, 0, 0}});
    run(sim, seen, 1);
    CHECK(distance_xy(pos(sim, b), Vec3{900, 0, 0}) > 500);
    run(sim, seen, s.arrest.give_up_time + 1);
    CHECK(state(sim, b).gave_up == 0);
    CHECK(sim.struggle_of(b) == Struggle::None);
    CHECK_FALSE(state(sim, b).injured);
    CHECK(hit_seen);
}

TEST_CASE("fists: a civilian that is beaten cowers and gives up, a busy player's unit carries on") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId civ = person(sim, "", {60, 0, 0});
    Seen seen;
    sim.execute(cmd::FistFight{a, civ, true, ActionInsert::NewList});
    run(sim, seen, 2);
    const Mover* mc = sim.world().mover(civ);
    CHECK((mc->actions.empty() || mc->actions.front().type != Action::Type::FistFight)); // no fighting back
    run_until(sim, seen, 30, [&] { return state(sim, civ).injured; });
    CHECK(state(sim, civ).injured); // a fight to the end goes on after it gave up
    CHECK(seen.count("GaveUp") >= 1);

    // A police officer walking somewhere for the player is not drawn into the fight.
    const ObjectId cop = person(sim, "cop.e4p", {0, 500, 0});
    const ObjectId b = person(sim, "gangster.e4p", {0, 560, 0});
    sim.execute(cmd::MoveTo{cop, {3000, 500, 0}});
    sim.execute(cmd::FistFight{b, cop, false, ActionInsert::NewList});
    run(sim, seen, 1.5f);
    const Mover* mcop = sim.world().mover(cop);
    REQUIRE_FALSE(mcop->actions.empty());
    CHECK(mcop->actions.front().type == Action::Type::Move);
}

TEST_CASE("fists: an idle officer that is attacked fights back until the attacker gives up") {
    SimSetup s = setup();
    Simulation sim(s);
    const ObjectId cop = person(sim, "cop.e4p", {0, 0, 0});
    const ObjectId g = person(sim, "gangster.e4p", {80, 0, 0});
    sim.execute(cmd::FistFight{g, cop, false, ActionInsert::NewList});
    Seen seen;
    REQUIRE(run_until(sim, seen, 3, [&] {
                const Mover* m = sim.world().mover(cop);
                return !m->actions.empty() && m->actions.front().type == Action::Type::FistFight;
            }) > 0);
    CHECK(sim.world().mover(cop)->actions.front().other == g);
    run_until(sim, seen, 30, [&] { return state(sim, g).gave_up > 0 || state(sim, cop).injured; });
    CHECK(state(sim, g).gave_up > 0);
    CHECK_FALSE(state(sim, cop).injured);
    run(sim, seen, 1);
    CHECK(sim.world().mover(cop)->actions.empty()); // won
}
