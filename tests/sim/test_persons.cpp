// Casualties in the simulation: health, injury, life drain and gain, death, treatment,
// lifting, carrying, putting down and loading into a vehicle (docs/sim.md, "Casualties").
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/simulation.hpp"
#include "sim_test_maps.hpp"
#include "oe/sim/treatment.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup person_setup() {
    SimSetup s;
    model::UnitPrototype rtw;
    rtw.type = 24;
    rtw.mover_class = model::MoverClass::Truck;
    rtw.passengers = 2;
    rtw.transports = 1;
    rtw.doors = {{{80, -50, 60}, model::DoorUse::Person, false}, {{-150, 0, 60}, model::DoorUse::Special, false}};
    s.units["rtw.e4p"] = rtw;
    s.vehicle_sizes["rtw.e4p"] = {300, 120};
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
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, Vec3 at, PlayerId owner = kNoPlayer) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, "", at, 0, owner});
    return id;
}

const PersonState& person(const Simulation& sim, ObjectId id) {
    const PersonState* p = sim.persons().find(id);
    REQUIRE(p);
    return *p;
}

void run(Simulation& sim, float seconds) {
    const auto ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
    }
}

template <class E> int count_events(const Simulation& sim, ObjectId id) {
    int n = 0;
    for (const auto& e : sim.events()) {
        if (const auto* x = std::get_if<E>(&e); x && x->object == id) {
            ++n;
        }
    }
    return n;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

} // namespace

TEST_CASE("persons: defaults from the prototype, the map traits and the owner") {
    SimSetup setup = person_setup();
    setup.person_traits = [](const model::MapObject& o) -> std::optional<model::PersonTraits> {
        if (o.name != "casualty") {
            return std::nullopt;
        }
        model::PersonTraits t;
        t.injured = true;
        t.health = 0;
        t.life = 600;
        t.injury_reason = 2;
        t.injured_life_drain = 4;
        return t;
    };
    model::Map map = test::flat_map();
    model::MapObject a;
    a.kind = model::MapObjectKind::Person;
    a.id = 1;
    a.name = "casualty";
    a.prototype = "civil.e4p";
    model::MapObject b = a;
    b.id = 2;
    b.name = "doc";
    b.prototype = "Doctor.e4p"; // any case
    map.objects = {a, b};
    Simulation sim(map, setup);

    const PersonState& c = person(sim, ObjectId{1});
    CHECK(c.injured);
    CHECK_FALSE(c.dead);
    CHECK(c.life == 600);
    CHECK(c.reason == InjuryReason::Shot);
    CHECK(c.injured_drain == 4);
    CHECK(c.role == PersonRole::Civilian);
    const PersonState& d = person(sim, ObjectId{2});
    CHECK(d.role == PersonRole::Squad);
    CHECK(d.health == 1000);
    CHECK_FALSE(d.injured);

    // The injured drains 4 a second.
    run(sim, 10);
    CHECK(person(sim, ObjectId{1}).life == doctest::Approx(560).epsilon(0.01));
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(ObjectId{1}));
    CHECK((snap.find(ObjectId{1})->flags & kInjured) != 0);
    CHECK(snap.find(ObjectId{1})->health == doctest::Approx(0.56f).epsilon(0.01));
    CHECK((snap.find(ObjectId{2})->flags & (kInjured | kDead)) == 0);

    // Spawned persons of a player are squad members.
    const ObjectId s = spawn(sim, ObjectKind::Person, "x.e4p", {0, 0, 0}, PlayerId{1});
    CHECK(person(sim, s).role == PersonRole::Squad);
}

TEST_CASE("persons: hurt, injured, drain, death") {
    Simulation sim(person_setup());
    const ObjectId p = spawn(sim, ObjectKind::Person, "civil.e4p", {0, 0, 0});
    sim.execute(cmd::MoveTo{p, {1000, 0, 0}});

    sim.execute(cmd::HurtPerson{p, InjuryReason::Shot, 400});
    CHECK(person(sim, p).health == 600);
    CHECK_FALSE(person(sim, p).injured);

    sim.execute(cmd::HurtPerson{p, InjuryReason::Shot, 700});
    CHECK(person(sim, p).injured);
    CHECK(person(sim, p).health == 0);
    CHECK(person(sim, p).life == 1000);
    CHECK(person(sim, p).reason == InjuryReason::Shot);
    // Who goes down stops.
    CHECK(sim.world().mover(p)->actions.empty());
    sim.tick();
    CHECK(count_events<event::PersonInjured>(sim, p) == 1);

    // ... and cannot be sent anywhere.
    sim.submit(cmd::MoveTo{p, {500, 0, 0}});
    sim.tick();
    sim.tick();
    CHECK(sim.world().mover(p)->actions.empty());
    CHECK(pos(sim, p).x == doctest::Approx(0).epsilon(0.001));

    // Reset the three ticks already drained so this crosses exactly zero.
    sim.execute(cmd::SetPersonValue{p, PersonValue::Life, 1000});
    sim.execute(cmd::SetPersonValue{p, PersonValue::InjuredLifeDrain, 100});
    run(sim, 10.2f);
    // Four coma steps at one point per second, independent of the injury drain.
    CHECK(person(sim, p).life == doctest::Approx(-0.2f));
    CHECK_FALSE(person(sim, p).dead);
    CHECK(person(sim, p).dying > 0);
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK((snap.find(p)->flags & kDying) != 0);
    CHECK((snap.find(p)->flags & kInjured) != 0);
    CHECK(snap.find(p)->health == doctest::Approx(29.8f / 30));
    run(sim, 29.3f);
    CHECK_FALSE(person(sim, p).dead);
    bool died = false;
    for (int i = 0; i < 60 && !died; ++i) {
        sim.tick();
        died = count_events<event::PersonDied>(sim, p) == 1;
    }
    CHECK(died);
    CHECK(person(sim, p).dead);
    CHECK(person(sim, p).dying == 0);
    CHECK(person(sim, p).injured); // the dead count as injured, as in the original
    sim.write_snapshot(snap);
    CHECK((snap.find(p)->flags & kDead) != 0);
    CHECK((snap.find(p)->flags & kInjured) == 0);

    // Setting life brings nobody back.
    sim.execute(cmd::SetPersonValue{p, PersonValue::Life, 500});
    CHECK(person(sim, p).life == 0);
}

TEST_CASE("persons: Injure, Kill, SetLife 0, contamination") {
    Simulation sim(person_setup());
    const ObjectId a = spawn(sim, ObjectKind::Person, "civil.e4p", {0, 0, 0});
    const ObjectId b = spawn(sim, ObjectKind::Person, "civil.e4p", {100, 0, 0});
    const ObjectId c = spawn(sim, ObjectKind::Person, "civil.e4p", {200, 0, 0});
    const ObjectId d = spawn(sim, ObjectKind::Person, "civil.e4p", {300, 0, 0});

    sim.execute(cmd::InjurePerson{a, InjuryReason::Energy});
    CHECK(person(sim, a).injured);
    CHECK(person(sim, a).reason == InjuryReason::Energy);

    sim.execute(cmd::KillPerson{b, InjuryReason::Fire});
    CHECK(person(sim, b).dead);
    CHECK(person(sim, b).injured);

    sim.execute(cmd::SetPersonValue{c, PersonValue::Life, 0});
    sim.execute(cmd::SetPersonValue{c, PersonValue::Health, 0});
    CHECK_FALSE(person(sim, c).dead);
    sim.tick();
    CHECK_FALSE(person(sim, c).injured);
    CHECK(person(sim, c).life == 0);
    CHECK(person(sim, c).health == 0);

    // Contamination causes the injury. Only the injury drain continues once down.
    sim.execute(cmd::Contaminate{d, cmd::ContaminationKind::Chemical, true});
    sim.execute(cmd::SetPersonValue{d, PersonValue::ContaminationLifeDrain, 200});
    CHECK(person(sim, d).contamination == kContamChemical);
    run(sim, 5.5f);
    CHECK(person(sim, d).injured);
    CHECK(person(sim, d).reason == InjuryReason::ContamChemical);
    const float life = person(sim, d).life;
    run(sim, 1);
    CHECK(person(sim, d).life == doctest::Approx(life - person(sim, d).injured_drain).epsilon(0.00001));
    sim.execute(cmd::Contaminate{d, cmd::ContaminationKind::Chemical, false});
    CHECK(person(sim, d).contamination == 0);
}

TEST_CASE("persons: a doctor treats an injured person until life is full") {
    Simulation sim(person_setup());
    const ObjectId doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId pat = spawn(sim, ObjectKind::Person, "civil.e4p", {400, 0, 0});
    sim.execute(cmd::InjurePerson{pat, InjuryReason::Shot});
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, 300});
    CHECK_FALSE(person(sim, pat).classified);

    // Out of reach: the doctor walks up first, then treats.
    sim.execute(cmd::Heal{doc, pat, false, ActionInsert::NewList});
    run(sim, 10);
    CHECK(sim.being_treated(pat));
    CHECK(person(sim, pat).healer == doc);
    CHECK(person(sim, pat).classified);
    CHECK(distance_xy(pos(sim, doc), pos(sim, pat)) < 250);
    {
        Snapshot snap; // the infobar shows the patient beside the selected doctor
        sim.write_snapshot(snap);
        REQUIRE(snap.find(doc));
        CHECK(snap.find(doc)->patient == pat);
        CHECK_FALSE(snap.find(pat)->patient);
    }
    const float during = person(sim, pat).life;
    CHECK(during > 300);

    // Gain 10 minus drain 2 per second once treatment takes effect.
    bool treated = false;
    for (int i = 0; i < 20 * 90 && !treated; ++i) {
        sim.tick();
        treated = count_events<event::PersonTreated>(sim, pat) == 1;
    }
    CHECK(treated);
    CHECK(person(sim, pat).stable);
    CHECK(person(sim, pat).injured); // still lies there: transport is next
    // The doctor stays with it at full life until the next order.
    const float full = person(sim, pat).life;
    run(sim, 10);
    CHECK(sim.world().mover(doc)->actions.size() == 1);
    CHECK(sim.being_treated(pat));
    sim.execute(cmd::MoveTo{doc, {0, 0, 0}, ActionInsert::Append});
    run(sim, 10);
    CHECK_FALSE(sim.being_treated(pat));
    CHECK(distance_xy(pos(sim, doc), {0, 0, 0}) < 50);
    // Stable: no more drain.
    CHECK(person(sim, pat).life == full);
}

TEST_CASE("persons: the doctor sets down and retrieves the emergency case during treatment") {
    Simulation sim(person_setup());
    const ObjectId doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {}, PlayerId{1});
    const ObjectId pat = spawn(sim, ObjectKind::Person, "civil.e4p", {50, 0, 0});
    sim.execute(cmd::InjurePerson{pat});
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, 930});
    sim.execute(cmd::SetEquipment{doc, model::kEquipEmergencyCase});
    sim.execute(cmd::Heal{doc, pat});
    using P = TreatmentPhase;
    Snapshot snap;
    SUBCASE("a scripted prop takes precedence") {
        sim.execute(cmd::PlaceInRightHand{doc, "custom bag"});
        run(sim, 2);
        sim.write_snapshot(snap);
        REQUIRE(snap.find(doc));
        CHECK(snap.find(doc)->hand_model != 0);
        CHECK_FALSE(case_on_ground(static_cast<P>(snap.find(doc)->pose.phase)));
        CHECK((snap.find(doc)->pose.bits & kPoseActionClip) == 0);
        CHECK(sim.being_treated(pat));
    }
    SUBCASE("a script puts its own case down for this treatment only") {
        sim.execute(cmd::PlaceInRightHand{doc, "custom bag"});
        run(sim, 2);
        sim.execute(cmd::PlaceInRightHand{doc, {}});
        run(sim, 40);
        sim.write_snapshot(snap);
        const auto* state = snap.find(doc);
        REQUIRE(state);
        CHECK(state->hand_model == 0);
        CHECK(state->equipment == model::kEquipEmergencyCase);
        CHECK(static_cast<P>(state->pose.phase) == P::ScriptedCase);
        CHECK((state->pose.bits & kPoseActionClip) == 0);
        CHECK(sim.being_treated(pat));
        sim.execute(cmd::ClearActions{doc});
        sim.write_snapshot(snap);
        REQUIRE(snap.find(doc));
        CHECK(static_cast<P>(snap.find(doc)->pose.phase) != P::ScriptedCase);
    }
    SUBCASE("the native case follows treatment phases") {
        constexpr std::array names{"putobj", "putobj_b", "kneeldown", "treatinjured1", "standup", "putobj",
                                   "putobj_b", "idleequipped"};
        std::size_t next = 0;
        for (int tick = 0; tick < 500 && next < names.size(); ++tick) {
            sim.tick();
            sim.write_snapshot(snap);
            const auto* state = snap.find(doc);
            REQUIRE(state);
            if (state->pose.phase == next) continue;
            REQUIRE(state->pose.phase == next + 1);
            CHECK((state->pose.bits & kPoseActionClip) != 0);
            CHECK(sim.animation_name(state->animation) == names[next]);
            CHECK(case_on_ground(static_cast<P>(state->pose.phase)) == (next >= 1 && next <= 5));
            CHECK(state->equipment == model::kEquipEmergencyCase);
            ++next;
        }
        CHECK(next == names.size());
        CHECK(person(sim, pat).stable);
        CHECK(sim.being_treated(pat));
        sim.execute(cmd::ClearActions{doc});
        sim.write_snapshot(snap);
        REQUIRE(snap.find(doc));
        CHECK((snap.find(doc)->pose.bits & kPoseActionClip) == 0);
        CHECK(snap.find(doc)->equipment == model::kEquipEmergencyCase);
    }
}

TEST_CASE("persons: a medic at a fully treated patient lets go when it is lifted") {
    Simulation sim(person_setup());
    const ObjectId doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {}, PlayerId{1});
    const ObjectId team = spawn(sim, ObjectKind::Person, "paramedic.e4p", {120, 0, 0}, PlayerId{1});
    const ObjectId pat = spawn(sim, ObjectKind::Person, "civil.e4p", {50, 0, 0});
    sim.execute(cmd::InjurePerson{pat});
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, 980});
    sim.execute(cmd::Heal{doc, pat});
    run(sim, 15);
    REQUIRE(person(sim, pat).stable);
    REQUIRE(sim.being_treated(pat));
    sim.execute(cmd::Lift{team, pat});
    run(sim, 3);
    CHECK(person(sim, pat).carried_by == team);
    CHECK(sim.world().mover(doc)->actions.empty());
}

TEST_CASE("persons: keeping alive holds life; leaving lets it drain again") {
    Simulation sim(person_setup());
    const ObjectId doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId pat = spawn(sim, ObjectKind::Person, "civil.e4p", {50, 0, 0});
    sim.execute(cmd::InjurePerson{pat, InjuryReason::Shot});
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, 500});
    sim.execute(cmd::Heal{doc, pat, true, ActionInsert::NewList});
    run(sim, 5);
    CHECK(sim.being_treated(pat));
    CHECK(person(sim, pat).life == doctest::Approx(500));
    CHECK(sim.world().mover(doc)->actions.size() == 1); // keeps at it

    sim.execute(cmd::ClearActions{doc});
    run(sim, 5);
    CHECK_FALSE(sim.being_treated(pat));
    CHECK(person(sim, pat).life == doctest::Approx(490).epsilon(0.01));
}

TEST_CASE("persons: a wounded squad member is treated back to full health") {
    Simulation sim(person_setup());
    const ObjectId doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId ff = spawn(sim, ObjectKind::Person, "ff.e4p", {50, 0, 0}, PlayerId{1});
    sim.execute(cmd::HurtPerson{ff, InjuryReason::Fire, 100});
    CHECK(person(sim, ff).wounded_squad());
    sim.execute(cmd::Heal{doc, ff, false, ActionInsert::NewList});
    run(sim, 12);
    CHECK(person(sim, ff).health == 1000);
    CHECK_FALSE(person(sim, ff).wounded_squad());
    CHECK(sim.world().mover(doc)->actions.empty());
}

TEST_CASE("persons: lift, carry, put down, load into an ambulance") {
    Simulation sim(person_setup());
    const ObjectId team = spawn(sim, ObjectKind::Person, "paramedic.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId pat = spawn(sim, ObjectKind::Person, "civil.e4p", {300, 0, 0});
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", {0, 1500, 0}, PlayerId{1});
    CHECK(person(sim, team).paramedic_team);

    // Not injured: nothing to lift.
    sim.execute(cmd::Lift{team, pat, ActionInsert::NewList});
    sim.tick();
    CHECK_FALSE(person(sim, team).carrying);

    sim.execute(cmd::InjurePerson{pat, InjuryReason::Shot});
    sim.execute(cmd::Lift{team, pat, ActionInsert::NewList});
    run(sim, 6);
    CHECK(person(sim, team).carrying == pat);
    CHECK(person(sim, pat).carried_by == team);
    CHECK(sim.world().mover(team)->linked == pat);

    // The carried person goes along.
    sim.execute(cmd::MoveTo{team, {0, -500, 0}});
    run(sim, 8);
    CHECK(distance_xy(pos(sim, pat), pos(sim, team)) < 1);
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK((snap.find(pat)->flags & kCarried) != 0);

    // Treating a carried person is refused.
    const ObjectId doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {0, -450, 0}, PlayerId{1});
    sim.execute(cmd::Heal{doc, pat, false, ActionInsert::NewList});
    sim.tick();
    CHECK_FALSE(sim.being_treated(pat));

    // Put down in front.
    sim.execute(cmd::UnloadPerson{team});
    run(sim, 2);
    CHECK_FALSE(person(sim, team).carrying);
    CHECK_FALSE(person(sim, pat).carried_by);
    CHECK(distance_xy(pos(sim, pat), pos(sim, team)) > 30);

    // Lift again and get into the ambulance: the patient takes the transport place.
    sim.execute(cmd::Lift{team, pat, ActionInsert::NewList});
    sim.execute(cmd::EnterVehicle{team, rtw, ActionInsert::Append});
    run(sim, 30);
    const Mover* v = sim.world().mover(rtw);
    REQUIRE(v);
    CHECK(std::find(v->passengers.begin(), v->passengers.end(), team) != v->passengers.end());
    CHECK(std::find(v->transports.begin(), v->transports.end(), pat) != v->transports.end());
    CHECK((sim.world().flags(sim.world().slot(pat)) & kInVehicle) != 0);
    // Inside, the team still has the patient on its stretcher (BFERF's hospital script asks).
    run(sim, 3);
    CHECK(person(sim, team).carrying == pat);
    CHECK(person(sim, pat).carried_by == team);

    // Exiting as a team releases both places and preserves the carry until put down.
    sim.execute(cmd::LeaveVehicle{team});
    run(sim, 2);
    CHECK(v->passengers.empty());
    CHECK(v->transports.empty());
    CHECK_FALSE(sim.world().mover(pat)->vehicle);
    CHECK(person(sim, team).carrying == pat);
    CHECK(person(sim, pat).carried_by == team);
    CHECK(sim.world().mover(team)->linked == pat);
    CHECK(distance_xy(pos(sim, pat), pos(sim, team)) < 1);
    const auto flags = sim.world().flags(sim.world().slot(pat));
    CHECK((flags & (kHidden | kInVehicle | kCarried)) == kCarried);
    sim.execute(cmd::UnloadPerson{team});
    run(sim, 2);
    CHECK_FALSE(person(sim, pat).carried_by);
    CHECK(distance_xy(pos(sim, pat), pos(sim, team)) > 30);
}

TEST_CASE("persons: a paramedic team carries on its stretcher as its injured prototype") {
    SimSetup setup = person_setup();
    setup.units["paramedicinjured.e4p"] = setup.units.at("paramedic.e4p");
    Simulation sim(setup);
    const ObjectId team = spawn(sim, ObjectKind::Person, "paramedic.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId pat = spawn(sim, ObjectKind::Person, "civil.e4p", {300, 0, 0});
    const auto prototype = [&] { return sim.world().prototype(sim.world().slot(team)); };
    // A command a script gave the team survives carrying.
    sim.execute(cmd::AssignCommand{team, "PcmdStretcherVehicle"});
    sim.execute(cmd::InjurePerson{pat, InjuryReason::Shot});
    sim.execute(cmd::Lift{team, pat, ActionInsert::NewList});
    run(sim, 6);
    REQUIRE(person(sim, team).carrying == pat);
    CHECK(prototype() == "paramedicinjured.e4p");
    CHECK(person(sim, team).paramedic_team);
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK((snap.find(pat)->pose.bits & kPoseStretcher) != 0);

    // Put down: the team is itself again, the casualty lies on the ground.
    sim.execute(cmd::UnloadPerson{team});
    run(sim, 2);
    CHECK(prototype() == "paramedic.e4p");
    CHECK(sim.world().commands(sim.world().slot(team)).back().name == "PcmdStretcherVehicle");
    sim.write_snapshot(snap);
    CHECK((snap.find(pat)->pose.bits & kPoseStretcher) == 0);

    // A firefighter carries without a stretcher: no prototype to change to.
    const ObjectId doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {0, 0, 0}, PlayerId{1});
    sim.execute(cmd::Lift{doc, pat, ActionInsert::NewList});
    run(sim, 6);
    CHECK(person(sim, doc).carrying == pat);
    CHECK(sim.world().prototype(sim.world().slot(doc)) == "doctor.e4p");
}

TEST_CASE("persons: a carrier going down drops the person") {
    Simulation sim(person_setup());
    const ObjectId ff = spawn(sim, ObjectKind::Person, "ff.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId pat = spawn(sim, ObjectKind::Person, "civil.e4p", {50, 0, 0});
    sim.execute(cmd::InjurePerson{pat, InjuryReason::Fire});
    sim.execute(cmd::Lift{ff, pat, ActionInsert::NewList});
    run(sim, 2);
    REQUIRE(person(sim, ff).carrying == pat);
    sim.execute(cmd::InjurePerson{ff, InjuryReason::Fire});
    CHECK_FALSE(person(sim, ff).carrying);
    CHECK_FALSE(person(sim, pat).carried_by);
}

TEST_CASE("persons: an arrested person follows the officer, rides in the car and is released") {
    Simulation sim(person_setup());
    const ObjectId cop = spawn(sim, ObjectKind::Person, "doctor.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId crook = spawn(sim, ObjectKind::Person, "civil.e4p", {300, 0, 0});
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", {0, 1500, 0}, PlayerId{1});

    sim.execute(cmd::Arrest{cop, crook, false, ActionInsert::NewList});
    run(sim, 8);
    CHECK(person(sim, cop).leading == crook);
    CHECK(person(sim, crook).led_by == cop);
    CHECK(person(sim, crook).arrested);
    CHECK(sim.world().mover(cop)->linked == crook);
    Snapshot snap; // what the view draws the held person and the officer's grip from
    sim.write_snapshot(snap);
    REQUIRE(snap.find(crook));
    CHECK((snap.find(crook)->pose.bits & kPoseLed) != 0);
    CHECK(snap.find(crook)->pose.other == cop);
    CHECK((snap.find(cop)->pose.bits & kPoseLeading) != 0);
    CHECK(snap.find(cop)->pose.other == crook);

    // Walking away: the suspect keeps a fixed offset and the officer's rotation.
    sim.execute(cmd::MoveTo{cop, {0, -600, 0}});
    run(sim, 10);
    const float d = distance_xy(pos(sim, crook), pos(sim, cop));
    CHECK(d > 30);
    CHECK(d < 100);
    CHECK(sim.world().rotation(sim.world().slot(crook)).m[0][0] ==
          doctest::Approx(sim.world().rotation(sim.world().slot(cop)).m[0][0]));
    // An arrested or held person is not arrested again, and cannot be told to walk.
    const ObjectId other = spawn(sim, ObjectKind::Person, "doctor.e4p", {500, -600, 0}, PlayerId{1});
    sim.execute(cmd::Arrest{other, crook, false, ActionInsert::NewList});
    run(sim, 2);
    CHECK_FALSE(person(sim, other).leading);
    sim.execute(cmd::MoveTo{crook, {900, 900, 0}});
    run(sim, 2);
    CHECK(distance_xy(pos(sim, crook), pos(sim, cop)) < 100);

    // Release.
    sim.execute(cmd::Release{cop, ActionInsert::NewList});
    sim.tick();
    CHECK_FALSE(person(sim, cop).leading);
    CHECK_FALSE(person(sim, crook).led_by);
    CHECK_FALSE(person(sim, crook).arrested);
    CHECK(sim.world().mover(cop)->linked == kNoObject);

    // Arrest again and put into the car: the link ends, the arrest stays.
    sim.execute(cmd::Arrest{cop, crook, false, ActionInsert::NewList});
    run(sim, 8);
    REQUIRE(person(sim, cop).leading == crook);
    sim.execute(cmd::PutInVehicle{cop, rtw, kNoObject, ActionInsert::NewList});
    run(sim, 30);
    const Mover* v = sim.world().mover(rtw);
    REQUIRE(v);
    CHECK(std::find(v->transports.begin(), v->transports.end(), crook) != v->transports.end());
    CHECK_FALSE(person(sim, cop).leading);
    CHECK_FALSE(person(sim, crook).led_by);
    CHECK(person(sim, crook).arrested);

    sim.execute(cmd::AddPassenger{rtw, cop});
    REQUIRE(sim.world().mover(cop)->vehicle == rtw);
    sim.execute(cmd::LeaveVehicle{cop});
    sim.tick();
    CHECK_FALSE(sim.world().mover(cop)->vehicle);
    CHECK(sim.world().mover(crook)->vehicle == rtw);
    CHECK(person(sim, crook).arrested);
    CHECK(v->transports == std::vector{crook});
}

TEST_CASE("persons: boarding an escort and prisoner requires both places on arrival") {
    auto setup = person_setup();
    auto& officer = setup.units["officer"].person.emplace();
    officer.role = static_cast<int>(PersonRole::Squad);
    officer.squad_type = 2;
    auto& van = setup.units["van"];
    van.type = model::vehicle_type::kPoliceMtw;
    van.passengers = 2;
    van.transports = 1;
    Simulation sim(setup);
    const auto cop = spawn(sim, ObjectKind::Person, "officer", {}, kHostPlayer);
    const auto suspect = spawn(sim, ObjectKind::Person, "civil.e4p", {300, 0, 0});
    const auto car = spawn(sim, ObjectKind::Vehicle, "van", {0, 1500, 0}, kHostPlayer);
    const auto other = spawn(sim, ObjectKind::Person, "civil.e4p", {500, -600, 0});
    sim.execute(cmd::Arrest{cop, suspect, false, ActionInsert::NewList});
    run(sim, 8);
    REQUIRE(person(sim, cop).leading == suspect);
    sim.execute(cmd::EnterVehicle{cop, car, ActionInsert::NewList});
    sim.tick();
    REQUIRE_FALSE(sim.world().mover(cop)->actions.empty());
    REQUIRE_FALSE(sim.world().mover(cop)->vehicle);

    SUBCASE("another prisoner takes the last transport place during the walk") {
        sim.execute(cmd::AddTransport{car, other});
        run(sim, 30);
        CHECK(sim.world().mover(cop)->actions.empty());
        CHECK(sim.world().mover(car)->transports == std::vector{other});
        CHECK(sim.world().mover(car)->passengers.empty());
        CHECK_FALSE(sim.world().mover(cop)->vehicle);
        CHECK_FALSE(sim.world().mover(suspect)->vehicle);
        CHECK(person(sim, cop).leading == suspect);
        CHECK(person(sim, suspect).led_by == cop);
        CHECK(sim.world().mover(cop)->linked == suspect);
    }
    SUBCASE("the prisoner and officer board together") {
        SUBCASE("both places stay free") {}
        SUBCASE("a script seats the same prisoner during the walk") {
            SUBCASE("the prisoner takes the last place") {}
            SUBCASE("a second transport place is still free") {
                sim.execute(cmd::SetMaxTransports{car, 2, true});
            }
            sim.execute(cmd::AddTransport{car, suspect});
            REQUIRE(sim.world().mover(suspect)->vehicle == car);
        }
        run(sim, 30);
        CHECK(sim.world().mover(car)->transports == std::vector{suspect});
        CHECK(sim.world().mover(car)->passengers == std::vector{cop});
        CHECK(sim.world().mover(cop)->vehicle == car);
        CHECK(sim.world().mover(suspect)->vehicle == car);
        CHECK_FALSE(sim.world().mover(cop)->linked);
        CHECK_FALSE(person(sim, cop).leading);
        CHECK_FALSE(person(sim, suspect).led_by);
    }
    CHECK(person(sim, suspect).arrested);
}

TEST_CASE("persons: a rescue dog does not reserve a transport place when its handler boards") {
    auto setup = person_setup();
    auto& dog = setup.units["dog"].person.emplace();
    dog.role = static_cast<int>(PersonRole::Squad);
    dog.rescue_dog = true;
    Simulation sim(setup);
    const auto handler = spawn(sim, ObjectKind::Person, "", {}, kHostPlayer);
    const auto partner = spawn(sim, ObjectKind::Person, "dog", {50, 0, 0}, kHostPlayer);
    const auto car = spawn(sim, ObjectKind::Vehicle, "", {0, 150, 0}, kHostPlayer);
    REQUIRE(sim.world().mover(car)->max_transports == 0);
    sim.execute(cmd::CallDog{handler, partner});
    sim.tick();
    REQUIRE(person(sim, handler).leading == partner);
    sim.execute(cmd::EnterVehicle{handler, car});
    run(sim, 3);
    CHECK(sim.world().mover(handler)->vehicle == car);
    CHECK_FALSE(sim.world().mover(partner)->vehicle);
    CHECK(sim.world().mover(car)->transports.empty());
}

TEST_CASE("persons: a hurt officer lets the arrested person go, a link does not arrest") {
    Simulation sim(person_setup());
    const ObjectId cop = spawn(sim, ObjectKind::Person, "doctor.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId crook = spawn(sim, ObjectKind::Person, "civil.e4p", {100, 0, 0});
    sim.execute(cmd::Arrest{cop, crook, true, ActionInsert::NewList});
    run(sim, 3);
    REQUIRE(person(sim, cop).leading == crook);
    CHECK_FALSE(person(sim, crook).arrested); // only linked
    sim.execute(cmd::InjurePerson{cop, InjuryReason::Shot});
    run(sim, 1);
    CHECK_FALSE(person(sim, cop).leading);
    CHECK_FALSE(person(sim, crook).led_by);
}

TEST_CASE("persons: fire heat injures, and its partial damage costs health") {
    Simulation sim(person_setup());
    const ObjectId p = spawn(sim, ObjectKind::Person, "civil.e4p", {0, 0, 0});
    REQUIRE(sim.fire().max_life(p) > 0);
    sim.execute(cmd::ReceivePersonEnergy{p, false, 100});
    sim.tick();
    const float health = person(sim, p).health;
    CHECK(health < 1000);
    CHECK_FALSE(person(sim, p).injured);
    sim.execute(cmd::ReceivePersonEnergy{p, false, 5000});
    CHECK(person(sim, p).injured);
    CHECK(person(sim, p).reason == InjuryReason::Fire);
    CHECK_FALSE(person(sim, p).dead); // down, not dead: its life drains from now on
}

TEST_CASE("persons: removed persons are dropped") {
    Simulation sim(person_setup());
    const ObjectId p = spawn(sim, ObjectKind::Person, "civil.e4p", {0, 0, 0});
    REQUIRE(sim.persons().find(p));
    sim.execute(cmd::Remove{p});
    sim.tick();
    CHECK_FALSE(sim.persons().find(p));
}

TEST_CASE("persons: a hidden casualty waits, one inside a vehicle does not") {
    Simulation sim(person_setup());
    const ObjectId scene = spawn(sim, ObjectKind::Person, "civil.e4p", {0, 0, 0});
    const ObjectId shown = spawn(sim, ObjectKind::Person, "civil.e4p", {400, 0, 0});
    for (const ObjectId p : {scene, shown}) {
        sim.execute(cmd::InjurePerson{p, InjuryReason::Shot});
    }
    sim.execute(cmd::SetHidden{scene, true}); // an accident scene free play keeps for later
    run(sim, 5);
    CHECK(person(sim, scene).life == doctest::Approx(1000));
    CHECK(person(sim, shown).life < 1000);
    sim.execute(cmd::SetHidden{scene, false}); // its event starts
    run(sim, 5);
    CHECK(person(sim, scene).life < 1000);
}

TEST_CASE("persons: a doctor revives a casualty whose life ran out, before its reserve runs out") {
    Simulation sim(person_setup());
    const ObjectId doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId pat = spawn(sim, ObjectKind::Person, "civil.e4p", {400, 0, 0});
    sim.execute(cmd::InjurePerson{pat, InjuryReason::Shot});
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, 0});
    REQUIRE(person(sim, pat).dying > 0);
    run(sim, 10);
    REQUIRE_FALSE(person(sim, pat).dead);
    // An ordinary treatment brings it back, and goes on as for any casualty.
    sim.execute(cmd::Heal{doc, pat, false, ActionInsert::NewList});
    run(sim, 10);
    CHECK_FALSE(person(sim, pat).dead);
    CHECK(person(sim, pat).dying == 0);
    CHECK(person(sim, pat).life > 0);
    CHECK(sim.being_treated(pat));
}

TEST_CASE("persons: a doctor inside the ambulance treats its patient by the vehicle") {
    Simulation sim(person_setup());
    const ObjectId team = spawn(sim, ObjectKind::Person, "paramedic.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {0, 900, 0}, PlayerId{1});
    const ObjectId pat = spawn(sim, ObjectKind::Person, "civil.e4p", {300, 0, 0});
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", {0, 1500, 0}, PlayerId{1});
    sim.execute(cmd::InjurePerson{pat, InjuryReason::Shot});
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, 300});
    sim.execute(cmd::Lift{team, pat, ActionInsert::NewList});
    sim.execute(cmd::EnterVehicle{team, rtw, ActionInsert::Append});
    sim.execute(cmd::EnterVehicle{doc, rtw, ActionInsert::NewList});
    run(sim, 30);
    REQUIRE(sim.world().mover(doc)->vehicle == rtw);
    REQUIRE(sim.world().mover(pat)->vehicle == rtw);

    // From outside, clicking the vehicle treats nobody.
    const ObjectId other = spawn(sim, ObjectKind::Person, "doctor.e4p", {0, 1200, 0}, PlayerId{1});
    sim.execute(cmd::Heal{other, rtw, false, ActionInsert::NewList});
    run(sim, 1);
    CHECK_FALSE(sim.being_treated(pat));

    const float before = person(sim, pat).life;
    sim.execute(cmd::Heal{doc, rtw, false, ActionInsert::NewList});
    run(sim, 5);
    CHECK(sim.being_treated(pat));
    CHECK(person(sim, pat).life > before);
    CHECK(sim.world().mover(doc)->vehicle == rtw); // treats from where it sits
}

TEST_CASE("persons: treatment offsets drain only after uninterrupted care") {
    Simulation sim(person_setup());
    const auto doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {}, kHostPlayer);
    const auto pat = spawn(sim, ObjectKind::Person, "civil.e4p", {50, 0, 0});
    sim.execute(cmd::InjurePerson{pat});
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, 500});
    sim.execute(cmd::Heal{doc, pat});
    run(sim, 3.5f);
    CHECK(person(sim, pat).life == doctest::Approx(493).epsilon(0.00001));
    sim.tick();
    CHECK(person(sim, pat).life == doctest::Approx(493.4).epsilon(0.00001));
    sim.execute(cmd::ClearActions{doc});
    const float held = person(sim, pat).life;
    sim.tick();
    sim.execute(cmd::Heal{doc, pat});
    run(sim, 1); // the delay starts again: no gain, and a helped patient loses nothing
    CHECK(person(sim, pat).life == doctest::Approx(held));
}

TEST_CASE("persons: idle doctor picks the closest casualty in reach") {
    auto setup = person_setup();
    setup.compat.lists["person_doctor_prototypes"] = {"doctor"};
    Simulation sim(setup);
    const auto doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {}, kHostPlayer);
    const auto far = spawn(sim, ObjectKind::Person, "civil.e4p", {110, 0, 0});
    const auto near = spawn(sim, ObjectKind::Person, "civil.e4p", {50, 0, 0});
    sim.execute(cmd::InjurePerson{far});
    sim.execute(cmd::InjurePerson{near});
    run(sim, 11);
    CHECK_FALSE(sim.being_treated(near));
    run(sim, 2);
    CHECK(sim.being_treated(near));
    CHECK(person(sim, near).healer == doc);
    CHECK_FALSE(sim.being_treated(far));
}

TEST_CASE("persons: carried casualties die below zero without the ground reserve") {
    Simulation sim(person_setup());
    const auto team = spawn(sim, ObjectKind::Person, "paramedic.e4p", {}, kHostPlayer);
    const auto pat = spawn(sim, ObjectKind::Person, "civil.e4p", {50, 0, 0});
    sim.execute(cmd::InjurePerson{pat});
    sim.execute(cmd::Lift{team, pat});
    run(sim, 2);
    REQUIRE(person(sim, pat).carried_by == team);
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, 0});
    CHECK_FALSE(person(sim, pat).dead);
    sim.tick();
    CHECK(person(sim, pat).dead);
    CHECK(count_events<event::PersonDied>(sim, pat) == 1);
}

TEST_CASE("persons: debris covers only flagged people still underneath it") {
    model::Map map = test::flat_map();
    model::MapObject debris;
    debris.id = 1;
    debris.bounds = {{-50, -50, -20}, {50, 50, 20}};
    model::MapObject patient;
    patient.id = 2;
    patient.kind = model::MapObjectKind::Person;
    patient.position = {30, 0, 0};
    patient.object_flags = 1u << 31;
    map.objects = {debris, patient};
    Simulation sim(map, person_setup());
    const ObjectId cover{1}, victim{2};
    CHECK(sim.has_blocked_person(cover));
    CHECK_FALSE(sim.has_blocked_person(victim));
    sim.execute(cmd::SetObjectFlags{victim, 0});
    CHECK_FALSE(sim.has_blocked_person(cover));
    sim.execute(cmd::SetObjectFlags{victim, patient.object_flags});
    CHECK(sim.has_blocked_person(cover));
    sim.execute(cmd::SetPosition{cover, {300, 0, 0}});
    CHECK_FALSE(sim.has_blocked_person(cover));
    sim.execute(cmd::Remove{cover});
    CHECK_FALSE(sim.has_blocked_person(cover));
}

TEST_CASE("persons: contamination sources move, replace their kind and stop when removed") {
    Simulation sim(person_setup());
    const auto source = spawn(sim, ObjectKind::Person, "civil", {});
    const auto victim = spawn(sim, ObjectKind::Person, "civil", {30, 40, 0});
    const auto upstairs = spawn(sim, ObjectKind::Person, "civil", {0, 0, 60});
    const auto remote = spawn(sim, ObjectKind::Person, "civil", {500, 0, 0});
    using Kind = cmd::ContaminationKind;
    const cmd::ContaminationArea area{source, Kind::Chemical, 50};
    sim.execute(CommandMessage{PlayerId{1}, area});
    sim.tick();
    CHECK(person(sim, victim).contamination == 0);
    sim.execute(area);
    sim.tick();
    CHECK(person(sim, source).contamination == kContamChemical);
    CHECK(person(sim, victim).contamination == kContamChemical);
    CHECK(person(sim, upstairs).contamination == 0);
    sim.execute(cmd::SetPosition{source, {510, 0, 0}});
    sim.execute(cmd::ContaminationArea{source, Kind::Biological, 50});
    sim.tick();
    CHECK(person(sim, remote).contamination == kContamBiological);
    CHECK(person(sim, victim).contamination == kContamChemical);
    sim.execute(cmd::Remove{source});
    sim.execute(cmd::Contaminate{remote, Kind::Biological, false});
    sim.tick();
    CHECK(person(sim, remote).contamination == 0);
}

TEST_CASE("persons: exposure rolls once per eligible kind and respects immunity") {
    auto setup = person_setup();
    setup.units["animal"].person.emplace().role = static_cast<int>(PersonRole::Animal);
    setup.units["dog"].person.emplace().rescue_dog = true;
    auto& protected_person = setup.units["protected"].person.emplace();
    protected_person.resistance[static_cast<std::size_t>(InjuryReason::ContamChemical)] = 100000;
    Simulation sim(setup);
    using Kind = cmd::ContaminationKind;
    const auto pet = spawn(sim, ObjectKind::Person, "animal", {});
    const auto dog = spawn(sim, ObjectKind::Person, "dog", {});
    const auto abc = spawn(sim, ObjectKind::Person, "protected", {});
    for (auto id : {pet, dog, abc}) {
        sim.execute(cmd::Expose{id, Kind::Chemical});
        CHECK(person(sim, id).contamination == 0);
    }
    sim.execute(cmd::Expose{abc, Kind::Atomic});
    CHECK(person(sim, abc).contamination == kContamAtomic);
    sim.execute(cmd::Contaminate{abc, Kind::Chemical});
    CHECK(person(sim, abc).contamination == (kContamAtomic | kContamChemical));
    sim.execute(cmd::Contaminate{abc, Kind::Atomic, false});
    sim.tick();
    CHECK(person(sim, abc).health == person(sim, abc).max_health);

    // Repeated trials with the same seed must agree. Increasing resistance can
    // only remove successes for the same sequence of random draws.
    const auto trials = [&](float resistance, std::uint32_t seed) {
        auto scenario = setup;
        scenario.seed = seed;
        Simulation trial(scenario);
        const auto id = spawn(trial, ObjectKind::Person, "civil", {});
        trial.execute(cmd::SetPersonResistance{id, InjuryReason::ContamBiological, resistance});
        std::vector<bool> results;
        for (int i = 0; i < 2048; ++i) {
            trial.execute(cmd::Expose{id, Kind::Biological});
            results.push_back(person(trial, id).contamination == kContamBiological);
            trial.execute(cmd::Contaminate{id, Kind::Biological, false});
        }
        return results;
    };
    const auto half = trials(0.5f, 1);
    CHECK(half == trials(0.5f, 1));
    CHECK(half != trials(0.5f, 2));
    const auto count = std::count(half.begin(), half.end(), true);
    CHECK(count > 900);
    CHECK(count < 1150);
    const auto resistant = trials(0.75f, 1);
    CHECK(std::count(resistant.begin(), resistant.end(), true) < count);
    for (std::size_t i = 0; i < half.size(); ++i) {
        if (resistant[i]) REQUIRE(half[i]);
    }
}

TEST_CASE("persons: contaminated people spread their first kind within a strict three-dimensional radius") {
    using Kind = cmd::ContaminationKind;
    for (auto kind : {Kind::Atomic, Kind::Chemical, Kind::Biological}) {
        Simulation sim(person_setup());
        // Visit the exposed person first so secondary transmission waits a tick.
        const auto near = spawn(sim, ObjectKind::Person, "civil", {0, 0, 124});
        const auto edge = spawn(sim, ObjectKind::Person, "civil", {75, 100, 0});
        const auto source = spawn(sim, ObjectKind::Person, "civil", {});
        sim.execute(cmd::Contaminate{source, kind});
        if (kind == Kind::Chemical) sim.execute(cmd::Contaminate{source, Kind::Biological});
        if (kind == Kind::Atomic) sim.execute(cmd::KillPerson{source, InjuryReason::Energy});
        sim.tick();
        CHECK(person(sim, edge).contamination == 0);
        const auto expected = kind == Kind::Atomic ? kContamAtomic : kind == Kind::Biological ? kContamBiological : 0;
        CHECK(person(sim, near).contamination == expected);
    }
}

TEST_CASE("persons: persistent sources retry each tick and skip already contaminated targets") {
    Simulation sim(person_setup());
    const auto source = spawn(sim, ObjectKind::Object, "source", {});
    const auto id = spawn(sim, ObjectKind::Person, "civil", {10, 0, 0});
    using Kind = cmd::ContaminationKind;
    sim.execute(cmd::SetPersonResistance{id, InjuryReason::ContamChemical, 1});
    sim.execute(cmd::ContaminationArea{source, Kind::Chemical, 10});
    sim.tick();
    CHECK(person(sim, id).contamination == 0);
    sim.execute(cmd::SetPersonResistance{id, InjuryReason::ContamChemical, 0});
    sim.tick();
    CHECK(person(sim, id).contamination == kContamChemical);
    sim.execute(cmd::ContaminationArea{source, Kind::Atomic, 10});
    sim.tick();
    CHECK(person(sim, id).contamination == kContamChemical);
    sim.execute(cmd::ContaminationArea{source, Kind::Atomic, 10, cmd::AreaOperation::Check});
    CHECK(person(sim, id).contamination == (kContamChemical | kContamAtomic));
}

TEST_CASE("persons: DekonP restarts treatment on arrival and releases only transport occupants") {
    auto setup = person_setup();
    setup.tick_rate = 4; // exact quarter seconds at the boundary
    setup.units["truck"].type = 5;
    setup.units["truck"].passengers = 1;
    setup.units["truck"].transports = 2;
    Simulation sim(setup);
    const auto truck = spawn(sim, ObjectKind::Vehicle, "truck", {});
    const auto crew = spawn(sim, ObjectKind::Person, "civil", {});
    sim.execute(cmd::AddPassenger{truck, crew});
    using Kind = cmd::ContaminationKind;
    sim.execute(cmd::Contaminate{crew, Kind::Chemical});
    CHECK_FALSE(sim.is_decontaminating(truck));
    const auto board = [&] {
        const auto id = spawn(sim, ObjectKind::Person, "civil", {150, 0, 0});
        for (auto kind : {Kind::Atomic, Kind::Chemical, Kind::Biological}) sim.execute(cmd::Contaminate{id, kind});
        sim.execute(cmd::EnterVehicle{id, truck});
        for (int i = 0; i < 40 && !sim.world().mover(id)->vehicle; ++i) sim.tick();
        REQUIRE(sim.world().mover(id)->vehicle == truck);
        REQUIRE(sim.is_decontaminating(truck));
        return id;
    };
    const auto first = board();
    run(sim, 4);
    const auto second = board();
    run(sim, 10);
    CHECK(sim.is_decontaminating(truck));
    CHECK(sim.world().mover(truck)->transports.size() == 2);
    CHECK(person(sim, first).contamination == (kContamAtomic | kContamChemical | kContamBiological));
    sim.tick();
    CHECK_FALSE(sim.is_decontaminating(truck));
    for (auto id : {first, second}) {
        CHECK(person(sim, id).contamination == 0);
        CHECK_FALSE(sim.world().mover(id)->vehicle);
    }
    CHECK(sim.world().mover(crew)->vehicle == truck);
    CHECK(person(sim, crew).contamination == kContamChemical);
}

TEST_CASE("persons: contaminated casualties are not treated, and views see who is contaminated") {
    auto setup = person_setup();
    setup.units["truck"].type = 5;
    setup.units["truck"].transports = 2;
    Simulation sim(setup);
    const auto doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {}, PlayerId{1});
    const auto patient = spawn(sim, ObjectKind::Person, "civil.e4p", {400, 0, 0});
    sim.execute(cmd::InjurePerson{patient, InjuryReason::Shot});
    sim.execute(cmd::SetPersonValue{patient, PersonValue::Life, 300});
    sim.execute(cmd::Contaminate{patient, cmd::ContaminationKind::Chemical});
    sim.execute(cmd::Heal{doc, patient, false, ActionInsert::NewList});
    run(sim, 5);
    CHECK_FALSE(sim.being_treated(patient));
    CHECK(person(sim, patient).life <= 300);
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    REQUIRE(snapshot.contaminated.size() == 1);
    CHECK(snapshot.contaminated[0].id == patient);
    CHECK(snapshot.contaminated[0].kinds == kContamChemical);
    CHECK(snapshot.decontaminating.empty());

    sim.execute(cmd::Contaminate{patient, cmd::ContaminationKind::Chemical, false});
    sim.execute(cmd::Heal{doc, patient, false, ActionInsert::NewList});
    run(sim, 10);
    CHECK(sim.being_treated(patient));

    // Contaminated during treatment: it stops.
    sim.execute(cmd::Contaminate{patient, cmd::ContaminationKind::Chemical});
    run(sim, 1);
    CHECK_FALSE(sim.being_treated(patient));

    const auto truck = spawn(sim, ObjectKind::Vehicle, "truck", {2000, 0, 0});
    const auto walker = spawn(sim, ObjectKind::Person, "civil.e4p", {2150, 0, 0});
    sim.execute(cmd::Contaminate{walker, cmd::ContaminationKind::Atomic});
    sim.execute(cmd::EnterVehicle{walker, truck});
    run(sim, 5);
    sim.write_snapshot(snapshot);
    REQUIRE(snapshot.decontaminating.size() == 1);
    CHECK(snapshot.decontaminating[0].vehicle == truck);
    CHECK(snapshot.decontaminating[0].left > 0.3f);
    CHECK(snapshot.decontaminating[0].left < 0.9f);
}

TEST_CASE("persons: DekonP reserves both transport slots before unloading a carrier") {
    auto setup = person_setup();
    setup.units["truck"].type = 5;
    setup.units["truck"].transports = 1;
    Simulation sim(setup);
    const auto truck = spawn(sim, ObjectKind::Vehicle, "truck", {});
    const auto carrier = spawn(sim, ObjectKind::Person, "doctor.e4p", {100, 0, 0});
    const auto patient = spawn(sim, ObjectKind::Person, "civil", {100, 0, 0});
    sim.execute(cmd::InjurePerson{patient, InjuryReason::Fire});
    sim.execute(cmd::Contaminate{patient, cmd::ContaminationKind::Chemical});
    sim.execute(cmd::SetCarried{patient, carrier, true});
    sim.execute(cmd::EnterVehicle{carrier, truck});
    run(sim, 3);
    CHECK_FALSE(sim.is_decontaminating(truck));
    CHECK(person(sim, carrier).carrying == patient);
    CHECK(sim.world().mover(truck)->transports.empty());
    sim.execute(cmd::SetMaxTransports{truck, 2, true});
    sim.execute(cmd::EnterVehicle{carrier, truck});
    run(sim, 3);
    REQUIRE(sim.is_decontaminating(truck));
    CHECK(sim.world().mover(truck)->transports.size() == 2);
    CHECK_FALSE(person(sim, patient).carried_by);
    run(sim, 11);
    CHECK_FALSE(sim.is_decontaminating(truck));
    CHECK(sim.world().mover(truck)->transports.empty());
    CHECK(person(sim, patient).contamination == 0);
    CHECK(person(sim, patient).injured);
}

TEST_CASE("persons: a moving contamination emitter follows its source until removal") {
    Simulation sim(person_setup());
    const auto emitter = spawn(sim, ObjectKind::Object, "emitter", {});
    const auto source = spawn(sim, ObjectKind::Object, "load", {500, 100, 25});
    const auto id = spawn(sim, ObjectKind::Person, "civil", {750, 100, 75});
    sim.execute(cmd::ContaminationByObject{emitter, source, cmd::ContaminationKind::Chemical, 35});
    sim.tick();
    CHECK(person(sim, id).contamination == 0);
    CHECK(pos(sim, emitter).z == 75);
    sim.execute(cmd::SetPosition{source, {750, 100, 25}});
    sim.tick();
    CHECK(person(sim, id).contamination == kContamChemical);
    sim.execute(cmd::Remove{source});
    sim.execute(cmd::Contaminate{id, cmd::ContaminationKind::Chemical, false});
    sim.tick();
    CHECK(sim.world().mover(emitter)->actions.empty());
    CHECK(person(sim, id).contamination == 0);
}

TEST_CASE("persons: DekonP waits through a pause and finishes only after stopping") {
    auto setup = person_setup();
    setup.units["truck"].transports = 1;
    Simulation sim(setup);
    const auto truck = spawn(sim, ObjectKind::Vehicle, "truck", {});
    sim.execute(cmd::SetVehicleRole{truck, 5});
    const auto id = spawn(sim, ObjectKind::Person, "civil", {100, 0, 0});
    sim.execute(cmd::Contaminate{id, cmd::ContaminationKind::Chemical});
    sim.execute(cmd::EnterVehicle{id, truck});
    for (int i = 0; i < 100 && !sim.is_decontaminating(truck); ++i) sim.tick();
    REQUIRE(sim.is_decontaminating(truck));
    sim.execute(cmd::SetGameSpeed{0});
    run(sim, 12);
    CHECK(sim.is_decontaminating(truck));
    sim.execute(cmd::SetGameSpeed{1});
    run(sim, 8);
    REQUIRE(sim.is_decontaminating(truck));
    sim.execute(cmd::MoveTo{truck, {10000, 0, 0}});
    run(sim, 4);
    REQUIRE(sim.world().mover(truck)->speed != 0);
    CHECK(sim.is_decontaminating(truck));
    CHECK(person(sim, id).contamination == kContamChemical);
    sim.execute(cmd::ClearActions{truck});
    sim.tick();
    sim.tick();
    CHECK_FALSE(sim.is_decontaminating(truck));
    CHECK(person(sim, id).contamination == 0);
    CHECK_FALSE(sim.world().mover(id)->vehicle);
}

TEST_CASE("persons: map roles distinguish bystanders from gangsters sharing a prototype") {
    PersonSystem persons;
    const model::PersonPrototype civilian;
    model::PersonTraits traits;
    traits.role = 3;
    traits.behaviour = 4;
    persons.add(ObjectId{1}, &civilian, &traits, false);
    const auto* dealer = persons.find(ObjectId{1});
    REQUIRE(dealer);
    CHECK(dealer->role == PersonRole::Gangster);
    CHECK(dealer->behaviour == 4);

    model::PersonPrototype prototype;
    prototype.role = 3;
    model::PersonTraits bystander;
    bystander.role = 1;
    persons.add(ObjectId{2}, &prototype, &bystander, false);
    CHECK(persons.find(ObjectId{2})->role == PersonRole::Civilian);
    persons.add(ObjectId{3}, &prototype, nullptr, false);
    CHECK(persons.find(ObjectId{3})->role == PersonRole::Gangster);
    prototype.role = 2;
    persons.add(ObjectId{4}, &prototype, &bystander, false);
    CHECK(persons.find(ObjectId{4})->role == PersonRole::Squad);
    prototype.role = 5;
    persons.add(ObjectId{5}, &prototype, &bystander, false);
    CHECK(persons.find(ObjectId{5})->role == PersonRole::Animal);
}

TEST_CASE("persons: animal damage drains maximum life and spends one update in coma") {
    SimSetup setup;
    setup.units["deer"].person.emplace().role = static_cast<int>(PersonRole::Animal);
    Simulation sim(setup);
    const auto deer = spawn(sim, ObjectKind::Person, "deer", {});
    sim.execute(cmd::SetPersonValue{deer, PersonValue::MaxLife, 400});
    sim.execute(cmd::SetPersonValue{deer, PersonValue::Life, 200});
    sim.execute(cmd::HurtPerson{deer, InjuryReason::Shot, 999});
    CHECK_FALSE(person(sim, deer).injured);
    sim.execute(cmd::HurtPerson{deer, InjuryReason::Shot, 1});
    CHECK(person(sim, deer).injured_drain == 400);
    CHECK(person(sim, deer).life == 200);
    run(sim, 0.45f);
    CHECK(person(sim, deer).life == 20);
    sim.tick();
    CHECK(person(sim, deer).comatose());
    CHECK(person(sim, deer).life == -30);
    CHECK_FALSE(person(sim, deer).dead);
    sim.tick();
    CHECK(person(sim, deer).dead);
    CHECK_FALSE(person(sim, deer).comatose());
    CHECK(person(sim, deer).life == -30);
    CHECK(count_events<event::PersonDied>(sim, deer) == 1);
    sim.tick();
    CHECK(count_events<event::PersonDied>(sim, deer) == 0);
}

TEST_CASE("persons: getting out never leaves a person inside a vehicle") {
    SimSetup setup = person_setup();
    model::UnitPrototype van = setup.units["rtw.e4p"];
    // The door lies well inside the body: the usual 60 units outward do not clear it.
    van.doors = {{{80, -10, 60}, model::DoorUse::Person, false}};
    setup.units["van.e4p"] = van;
    setup.vehicle_sizes["van.e4p"] = {300, 200};
    const model::Map map = test::flat_map();
    Simulation sim(map, setup);
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "van.e4p", {0, 0, 0});
    std::vector<ObjectId> cars = {car};
    bool neighbour = false;
    SUBCASE("on its own") {}
    SUBCASE("with a vehicle parked close by the door") {
        neighbour = true;
    }
    const ObjectId doctor = spawn(sim, ObjectKind::Person, "doctor.e4p", {80, -200, 0});
    sim.execute(cmd::EnterVehicle{doctor, car});
    run(sim, 10);
    REQUIRE(sim.world().mover(doctor)->vehicle == car);
    if (neighbour) {
        cars.push_back(spawn(sim, ObjectKind::Vehicle, "van.e4p", {0, -230, 0}));
    }
    sim.execute(cmd::LeaveVehicle{doctor});
    run(sim, 1);
    REQUIRE_FALSE(sim.world().mover(doctor)->vehicle);
    const Vec3 at = pos(sim, doctor);
    for (const ObjectId id : cars) {
        const Vec3 c = pos(sim, id);
        const bool inside = std::abs(at.x - c.x) < 150 && std::abs(at.y - c.y) < 100;
        CHECK_FALSE(inside);
    }
}

TEST_CASE("persons: a helped patient left alone holds its life until hurt again") {
    Simulation sim(person_setup());
    const auto doc = spawn(sim, ObjectKind::Person, "doctor.e4p", {}, kHostPlayer);
    const auto pat = spawn(sim, ObjectKind::Person, "civil.e4p", {50, 0, 0});
    sim.execute(cmd::InjurePerson{pat});
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, 500});
    sim.execute(cmd::Heal{doc, pat});
    run(sim, 6);
    REQUIRE(person(sim, pat).tended);
    sim.execute(cmd::ClearActions{doc});
    const float held = person(sim, pat).life;
    run(sim, 10);
    CHECK(person(sim, pat).life == doctest::Approx(held));
    // A script lowering the life does not restart the drain either.
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, 400});
    run(sim, 5);
    CHECK(person(sim, pat).life == doctest::Approx(400));
    // A new injury drains again.
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Revive, 1});
    sim.execute(cmd::InjurePerson{pat});
    const float fresh = person(sim, pat).life;
    run(sim, 5);
    CHECK(person(sim, pat).life < fresh);
}

TEST_CASE("persons: a script raising the life of a patient in a vehicle tends it") {
    Simulation sim(person_setup());
    const auto team = spawn(sim, ObjectKind::Person, "paramedic.e4p", {0, 0, 0}, PlayerId{1});
    const auto pat = spawn(sim, ObjectKind::Person, "civil.e4p", {300, 0, 0});
    const auto rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", {0, 1500, 0}, PlayerId{1});
    sim.execute(cmd::InjurePerson{pat, InjuryReason::Shot});
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, 500});
    CHECK_FALSE(person(sim, pat).tended); // outside a vehicle it is only a value
    sim.execute(cmd::Lift{team, pat, ActionInsert::NewList});
    sim.execute(cmd::EnterVehicle{team, rtw, ActionInsert::Append});
    run(sim, 30);
    REQUIRE(sim.world().mover(pat)->vehicle == rtw);
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, person(sim, pat).life + 25});
    CHECK(person(sim, pat).tended);
    const float held = person(sim, pat).life;
    run(sim, 10);
    CHECK(person(sim, pat).life == doctest::Approx(held));
}

TEST_CASE("persons: a patient put down from a stretcher stays visible and can be treated") {
    Simulation sim(person_setup());
    const auto team = spawn(sim, ObjectKind::Person, "paramedic.e4p", {0, 0, 0}, PlayerId{1});
    const auto pat = spawn(sim, ObjectKind::Person, "civil.e4p", {50, 0, 0});
    sim.execute(cmd::InjurePerson{pat, InjuryReason::Shot});
    sim.execute(cmd::SetPersonValue{pat, PersonValue::Life, 500});
    sim.execute(cmd::Lift{team, pat, ActionInsert::NewList});
    run(sim, 2);
    REQUIRE(person(sim, pat).carried_by == team);
    SUBCASE("unloaded by the team") {
        sim.execute(cmd::UnloadPerson{team});
        run(sim, 2);
    }
    SUBCASE("the team is removed while carrying") {
        sim.execute(cmd::DeleteOwner{team});
        run(sim, 1);
        REQUIRE_FALSE(sim.world().exists(team));
    }
    REQUIRE(sim.world().exists(pat));
    CHECK_FALSE(person(sim, pat).carried_by);
    CHECK_FALSE(sim.world().mover(pat)->vehicle);
    CHECK((sim.world().flags(sim.world().slot(pat)) & (kHidden | kInVehicle | kUnplaced | kCarried)) == 0);
    const auto doc = spawn(sim, ObjectKind::Person, "doctor.e4p", pos(sim, pat) + Vec3{60, 0, 0}, kHostPlayer);
    sim.execute(cmd::Heal{doc, pat});
    run(sim, 6);
    CHECK(sim.being_treated(pat));
    sim.execute(cmd::ClearActions{doc});
    const float held = person(sim, pat).life;
    run(sim, 10);
    CHECK(person(sim, pat).life == doctest::Approx(held));
}

TEST_CASE("persons: a patient a script takes off a team's transport can be lifted at once") {
    Simulation sim(person_setup());
    const auto team = spawn(sim, ObjectKind::Person, "paramedic.e4p", {0, 0, 0}, PlayerId{1});
    const auto other = spawn(sim, ObjectKind::Person, "doctor.e4p", {0, 1400, 0}, PlayerId{1});
    const auto pat = spawn(sim, ObjectKind::Person, "civil.e4p", {300, 0, 0});
    const auto rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", {0, 1500, 0}, PlayerId{1});
    sim.execute(cmd::InjurePerson{pat, InjuryReason::Shot});
    sim.execute(cmd::Lift{team, pat, ActionInsert::NewList});
    sim.execute(cmd::EnterVehicle{team, rtw, ActionInsert::Append});
    run(sim, 30);
    REQUIRE(person(sim, pat).carried_by == team);
    sim.execute(cmd::RemoveTransport{rtw, pat});
    CHECK_FALSE(person(sim, team).carrying);
    CHECK_FALSE(person(sim, pat).carried_by);
    CHECK((sim.world().flags(sim.world().slot(pat)) & (kHidden | kInVehicle | kCarried)) == 0);
    sim.execute(cmd::SetPosition{pat, pos(sim, other) + Vec3{50, 0, 0}});
    sim.execute(cmd::Lift{other, pat, ActionInsert::NewList});
    run(sim, 3);
    CHECK(person(sim, other).carrying == pat);
}

TEST_CASE("selection: a vehicle a script made uncommandable cannot be selected by players") {
    Simulation sim(person_setup());
    const auto rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", {0, 0, 0}, PlayerId{1});
    REQUIRE(sim.selectable_by(PlayerId{1}, rtw));
    sim.execute(CommandMessage{PlayerId{1}, cmd::SetSelected{rtw, true}});
    REQUIRE(sim.is_selected(rtw, PlayerId{1}));

    sim.execute(cmd::SetCommandable{rtw, false});
    CHECK_FALSE(sim.is_selected(rtw, PlayerId{1}));
    CHECK_FALSE(sim.selectable_by(PlayerId{1}, rtw));
    CHECK(sim.selectable_by(kSystemPlayer, rtw));
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK((snap.find(rtw)->flags & kNotSelectable) != 0);

    sim.execute(cmd::SetCommandable{rtw, true});
    CHECK(sim.selectable_by(PlayerId{1}, rtw));
    sim.write_snapshot(snap);
    CHECK((snap.find(rtw)->flags & kNotSelectable) == 0);
}
