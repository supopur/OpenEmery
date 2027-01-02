// Mission state (objectives, timers, countdown, counters), map triggers and the calls of
// the mission handler in oe::sim.
#include "sim_test_maps.hpp"
#include "oe/model/map.hpp"
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/commands.hpp"
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <limits>
#include <string>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

model::Map trigger_map() {
    model::Map map = test::flat_map();
    model::MapEntity trig;
    trig.kind = model::MapEntityKind::Trigger;
    trig.name = "alarm_zone";
    trig.area = model::MapPolygon{{{-50, -50, 0}, {50, -50, 0}, {50, 50, 0}, {-50, 50, 0}}, {}, {}};
    map.entities.push_back(trig);
    return map;
}

// Keeps every call but the ones made each tick.
struct Calls {
    std::vector<MissionCall> calls;
    int skip_actions = 0; // answer to PreAction

    void attach(Simulation& sim) {
        sim.set_mission_handler([this](const MissionCall& c) {
            if (c.kind != MissionCall::Kind::Update && c.kind != MissionCall::Kind::State) {
                calls.push_back(c);
            }
            return c.kind == MissionCall::Kind::PreAction ? skip_actions : 0;
        });
        sim.execute(cmd::SetMissionActive{true});
    }
    std::vector<MissionCall> of(MissionCall::Kind kind) const {
        std::vector<MissionCall> out;
        for (const MissionCall& c : calls) {
            if (c.kind == kind) out.push_back(c);
        }
        return out;
    }
};

void ticks(Simulation& sim, int n) {
    for (int i = 0; i < n; ++i) sim.tick();
}

} // namespace

TEST_CASE("sim mission: objectives, timers and the countdown") {
    Simulation sim(test::flat_map(), SimSetup{});
    Calls calls;
    calls.attach(sim);
    CHECK_FALSE(sim.mission_had_objective());

    sim.execute(cmd::AddMissionObjective{"OBJ_A", "comment_a", "hint_a", true});
    sim.execute(cmd::AddMissionObjective{"OBJ_B", "", "", false});
    CHECK(sim.mission_had_objective());
    CHECK(sim.has_mission_objective("OBJ_A"));
    CHECK_FALSE(sim.all_mission_objectives_accomplished());
    sim.execute(cmd::SetMissionObjectiveState{"OBJ_A", true, false});
    sim.execute(cmd::SetMissionObjectiveState{"OBJ_B", true, false});
    CHECK(sim.all_mission_objectives_accomplished());

    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.mission_objectives.size() == 2);
    CHECK(snap.mission.active);

    sim.execute(cmd::RemoveMissionObjective{"OBJ_A"});
    CHECK_FALSE(sim.has_mission_objective("OBJ_A"));
    sim.execute(cmd::RemoveAllMissionObjectives{});
    CHECK(sim.mission_objectives().empty());

    // Timers (single and interval, pause, resume, change)
    const float dt = sim.dt();
    sim.execute(cmd::StartMissionTimer{"single", 2 * dt, false, false});
    sim.execute(cmd::StartMissionTimer{"repeat", 2 * dt, true, false});
    sim.execute(cmd::SetMissionTimerPaused{"repeat", true});
    ticks(sim, 3);
    auto fired = calls.of(MissionCall::Kind::Timer);
    REQUIRE(fired.size() == 1);
    CHECK(fired[0].name == "single");
    CHECK_FALSE(sim.is_mission_timer_started("single"));
    CHECK(sim.is_mission_timer_started("repeat"));

    calls.calls.clear();
    sim.execute(cmd::SetMissionTimerPaused{"repeat", false});
    ticks(sim, 5);
    CHECK(calls.of(MissionCall::Kind::Timer).size() >= 2);
    sim.execute(cmd::ModifyMissionTimer{"repeat", 100.0f});
    CHECK(sim.mission_timer_left("repeat") > 99.0f);
    sim.execute(cmd::StopMissionTimer{"repeat"});
    CHECK_FALSE(sim.is_mission_timer_started("repeat"));

    // Countdown
    calls.calls.clear();
    sim.execute(cmd::SetMissionCountdownColor{{1.0f, 0.0f, 0.0f}});
    sim.execute(cmd::StartMissionCountdown{1});
    sim.execute(cmd::PauseMissionCountdown{true});
    const int second = static_cast<int>(1.0f / dt);
    ticks(sim, second + 2);
    CHECK(sim.mission_countdown().active);
    sim.execute(cmd::PauseMissionCountdown{false});
    ticks(sim, second + 2);
    CHECK_FALSE(sim.mission_countdown().active);
    CHECK(sim.mission_countdown().color.x == doctest::Approx(1.0f));
    CHECK(calls.of(MissionCall::Kind::CountDownEnded).size() == 1);

    // Ending: once, and nothing runs after it.
    sim.execute(cmd::StartMissionTimer{"late", dt, false, false});
    sim.execute(cmd::EndMission{static_cast<std::uint8_t>(MissionResult::Succeeded), "", "well done", 2.0f});
    CHECK(sim.mission_status().result == MissionResult::Succeeded);
    // The original only writes a line into the ticker and plays a sound.
    REQUIRE(sim.sounds().size() == 1);
    CHECK(sim.sounds()[0].path == "mod:Audio/FX/misc/points.wav");
    CHECK_FALSE(sim.sounds()[0].positional);
    CHECK_FALSE(sim.is_mission_timer_started("late"));
    sim.execute(cmd::EndMission{static_cast<std::uint8_t>(MissionResult::Failed), "r", "", 0.0f});
    CHECK(sim.mission_status().result == MissionResult::Succeeded);
}

TEST_CASE("sim mission: only built-in live counters lose their adjustments on recount") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {}, 0, kNoPlayer});
    const auto minimum = std::numeric_limits<std::int32_t>::min();
    const auto maximum = std::numeric_limits<std::int32_t>::max();
    sim.execute(cmd::SetMissionCounter{"Persons", minimum});
    CHECK(sim.mission_counter("Persons") == minimum);
    sim.execute(cmd::IncMissionCounter{"Persons", -1});
    CHECK(sim.mission_counter("Persons") == maximum);
    sim.execute(cmd::IncMissionCounter{"Persons"});
    CHECK(sim.mission_counter("Persons") == minimum);
    sim.execute(cmd::SetMissionCounter{"Vehicles", 2});
    sim.execute(cmd::SetMissionCounter{"Injured Persons", 3});
    sim.execute(cmd::SetMissionCounter{"Injured witnesses", -4});
    sim.execute(cmd::IncMissionCounter{"Burning time", 6});
    sim.execute(cmd::IncMissionCounter{"Civil deaths", 7});
    sim.execute(cmd::IncMissionCounter{"Prevented deaths", 8});
    sim.tick();
    CHECK(sim.mission_counter("persons") == 1);
    CHECK(sim.mission_counter("Vehicles") == 0);
    CHECK(sim.mission_counter("Injured Persons") == 0);
    CHECK(sim.mission_counter("Injured witnesses") == -4);
    CHECK(sim.mission_counter("Burning time") == 6);
    CHECK(sim.mission_counter("Civil deaths") == 7);
    CHECK(sim.mission_counter("Prevented deaths") == 8);
}

TEST_CASE("sim mission: population, injuries and deaths use distinct filters") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::SetMissionActive{true});
    const auto victim = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {}, 0, kNoPlayer});
    const auto swimmer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {200, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::SetPersonValue{swimmer, PersonValue::Role, static_cast<float>(PersonRole::Drowning)});
    sim.execute(cmd::InjurePerson{swimmer, InjuryReason::Drown});
    sim.execute(cmd::Contaminate{victim, cmd::ContaminationKind::Chemical});
    sim.execute(cmd::KillPerson{victim, InjuryReason::Energy});
    CHECK(sim.mission_counter("Civils") == 1);
    CHECK(sim.mission_counter("civilians") == 1);
    CHECK(sim.mission_counter("Drowning") == 1);
    CHECK(sim.mission_counter("Injured Civils") == 2);
    CHECK(sim.mission_counter("injured_civilians") == 2);
    CHECK(sim.mission_counter("Injured Persons") == 2);
    CHECK(sim.mission_counter("Dead Civils") == 1);
    sim.execute(cmd::SetHidden{victim, true});
    CHECK(sim.mission_counter("Persons") == 2);
    CHECK(sim.mission_counter("Civils") == 1);
    CHECK(sim.mission_counter("Dead Persons") == 1);
    CHECK(sim.mission_counter("Contaminated Persons") == 1);
    CHECK(sim.mission_counter("Injured Persons") == 1);
    sim.execute(cmd::Remove{victim});
    CHECK(sim.mission_counter("Dead Persons") == 0);
    CHECK(sim.mission_counter("Contaminated Persons") == 0);
}

TEST_CASE("sim mission: a rescue dog can only be recalled by one handler at a time") {
    SimSetup setup;
    auto& dog = setup.units["dog"].person.emplace();
    dog.role = static_cast<int>(PersonRole::Squad);
    dog.rescue_dog = true;
    Simulation sim(setup);
    const auto spawn = [&](const char* proto, float x) {
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, proto, "", {x, 0, 0}, 0, kHostPlayer});
        return id;
    };
    const auto first = spawn("", 0);
    const auto second = spawn("", 100);
    const auto a = spawn("dog", 50);
    const auto b = spawn("dog", 200);
    sim.execute(cmd::CallDog{first, a});
    sim.tick();
    REQUIRE(sim.persons().find(first)->leading == a);
    CHECK(sim.mission_counter("Free rescue dogs") == 1);

    // A specific call cannot take another handler's dog or substitute a different one.
    sim.execute(cmd::CallDog{second, a});
    sim.tick();
    CHECK_FALSE(sim.persons().find(second)->leading);
    CHECK(sim.persons().find(a)->led_by == first);
    sim.execute(cmd::CallDog{second, kNoObject});
    sim.tick();
    CHECK(sim.persons().find(second)->leading == b);
    CHECK(sim.mission_counter("Free rescue dogs") == 0);

    // A led rescue dog is not a prisoner to leave at the base.
    cmd::PushOrder base;
    base.object = first;
    base.kind = OrderKind::PutInBase;
    sim.execute(base);
    sim.tick();
    sim.tick();
    REQUIRE(sim.world().exists(a));
    CHECK(sim.persons().find(first)->leading == a);

    sim.execute(cmd::InjurePerson{a, InjuryReason::Shot});
    sim.tick();
    CHECK_FALSE(sim.world().mover(first)->linked);
    CHECK_FALSE(sim.persons().find(first)->leading);
    CHECK_FALSE(sim.persons().find(a)->led_by);
    CHECK(sim.mission_counter("Free rescue dogs") == 0);
}

TEST_CASE("sim mission: person availability filters hidden actors and distinguishes rescue dogs") {
    auto map = test::flat_map();
    map.groups = {{"info", {"message"}}};
    SimSetup setup;
    auto& dog = setup.units["dog"].person.emplace();
    dog.role = static_cast<int>(PersonRole::Squad);
    dog.rescue_dog = true;
    Simulation sim(map, setup);
    const auto medic = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {}, 0, kHostPlayer});
    sim.execute(cmd::SetPersonValue{medic, PersonValue::Role, static_cast<float>(PersonRole::Squad)});
    const auto dog_id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "dog", "", {300, 0, 0}, 0, kHostPlayer});
    sim.execute(cmd::SetMessageGroup{"info", medic});
    sim.execute(cmd::InjurePerson{medic, InjuryReason::Fire});
    CHECK(sim.mission_counter("Askable Persons") == 1);
    CHECK(sim.mission_counter("Wounded Squads") == 1);
    CHECK(sim.mission_counter("Free rescue dogs") == 1);
    sim.execute(cmd::SetHidden{medic, true});
    sim.execute(cmd::SetObjectFlags{dog_id, 1u << 13});
    CHECK(sim.mission_counter("Askable Persons") == 0);
    CHECK(sim.mission_counter("Wounded Squads") == 0);
    CHECK(sim.mission_counter("Free rescue dogs") == 0);
    sim.execute(cmd::SetObjectFlags{dog_id, 0});
    sim.execute(cmd::InjurePerson{dog_id, InjuryReason::Fire});
    CHECK(sim.mission_counter("Wounded Squads") == 0);
    CHECK(sim.mission_counter("Free rescue dogs") == 0);
}

TEST_CASE("sim mission: house commands distinguish the entrance, cutaway and accessibility flag") {
    SimSetup setup;
    auto& house = setup.units["house"];
    house.doors.emplace_back().id = 3;
    house.doors.back().entrance = true;
    house.doors.emplace_back().id = 4;
    Simulation sim(setup);
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "house", "", {}, 0, kNoPlayer});
    sim.execute(cmd::SetHouseState{id, 4, false, true});
    CHECK(sim.mission_counter("Locked Houses") == 0);
    CHECK(sim.mission_counter("Accessible Houses") == 0);
    sim.execute(cmd::SetObjectFlags{id, 64});
    sim.execute(cmd::SetHouseState{id, 3, false, true});
    CHECK(sim.mission_counter("Locked Houses") == 1);
    CHECK(sim.mission_counter("Accessible Houses") == 1);
    sim.execute(cmd::ShowCeiling{id, false, false});
    CHECK(sim.mission_counter("Accessible Houses") == 0);
    CHECK(sim.mission_counter("Accessible nb Objects") == 1);
    sim.execute(cmd::SetHidden{id, true});
    CHECK(sim.mission_counter("Locked Houses") == 0);
    CHECK(sim.mission_counter("Accessible nb Objects") == 0);
    CHECK(sim.mission_counter("Accessible Objects") == 1);
}

TEST_CASE("sim mission: hidden and burning props have separate equipment and interaction counts") {
    SimSetup setup;
    setup.fire.prototypes["tree"].children.emplace_back();
    Simulation sim(setup);
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "tree", "", {}, 0, kNoPlayer});
    sim.execute(cmd::SetObjectFlags{id, 512u | 128u | (1u << 19)});
    CHECK(sim.mission_counter("Cutable_Objects") == 1);
    CHECK(sim.mission_counter("Coolable_Objects") == 1);
    CHECK(sim.mission_counter("nb Objects with hose") == 1);
    sim.execute(cmd::SetFireValue{id, {}, FireValue::Temperature, 1000.0f});
    sim.tick();
    REQUIRE(sim.fire().is_burning(id));
    CHECK(sim.mission_counter("Cutable Objects") == 1);
    CHECK(sim.mission_counter("Cutable nb Objects") == 1);
    CHECK(sim.mission_counter("Cutable_Objects") == 0);
    CHECK(sim.mission_counter("Coolable_Objects") == 0);
    CHECK(sim.mission_counter("Extinguishable Objects") == 1);
    sim.execute(cmd::SetHidden{id, true});
    CHECK(sim.mission_counter("Extinguishable Objects") == 0);
    CHECK(sim.mission_counter("Objects with hose") == 1);
    CHECK(sim.mission_counter("nb Objects with hose") == 0);
}

TEST_CASE("sim mission: rescue vehicles and hose sources are counted once per visible unit") {
    SimSetup setup;
    setup.units["hydrant"].hydrant = true;
    auto& pump = setup.units["pump"];
    pump.type = model::vehicle_type::kFireSquad;
    pump.connectors.resize(4);
    Simulation sim(setup);
    const auto hydrant = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "hydrant", "", {}, 0, kNoPlayer});
    const auto truck = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "pump", "", {500, 0, 0}, 0, kHostPlayer});
    CHECK(sim.mission_counter("Free hose connections") == 2);
    sim.execute(cmd::SetHidden{hydrant, true});
    CHECK(sim.mission_counter("Free hose connections") == 1);
    sim.execute(cmd::SetVehicleRole{truck, model::vehicle_type::kTurntableLadder});
    CHECK(sim.mission_counter("Free hose connections") == 0);
    CHECK(sim.mission_counter("Free DLKs") == 1);
    sim.execute(cmd::SetVehicleRole{truck, model::vehicle_type::kBoatTrailer});
    CHECK(sim.mission_counter("Free DLKs") == 0);
    CHECK(sim.mission_counter("Free TFMB") == 1);
    sim.execute(cmd::SetVehicleRole{truck, model::vehicle_type::kRescueBoat});
    CHECK(sim.mission_counter("Free FMB") == 1);
    sim.execute(cmd::SetObjectFlags{truck, 1u << 13});
    CHECK(sim.mission_counter("Free FMB") == 0);
}

TEST_CASE("sim mission: squad vehicle census follows the current role independently of ownership") {
    SimSetup setup;
    setup.units["police"].type = model::vehicle_type::kPoliceCar;
    setup.units["taxi"].type = model::vehicle_type::kTaxi;
    Simulation sim(setup);
    const auto police = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "police", "", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "taxi", "", {750, 0, 0}, 0, kHostPlayer});
    sim.execute(cmd::SetHidden{police, true});
    CHECK(sim.mission_counter("Vehicles") == 2);
    CHECK(sim.mission_counter("Squad Vehicles") == 1);
    CHECK(sim.mission_counter("squad_vehicles") == 1);
    sim.execute(cmd::SetVehicleRole{police, model::vehicle_type::kGangsterGetaway});
    CHECK(sim.mission_counter("Squad Vehicles") == 0);
}

TEST_CASE("sim mission: duplicate objective keys keep their state and original comments") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::AddMissionObjective{"Evacuate", "complete", "pending", false});
    sim.execute(cmd::SetMissionObjectiveState{"evacuate", true, false});
    sim.execute(cmd::AddMissionObjective{"EVACUATE", "again", "new", false});
    REQUIRE(sim.mission_objectives().size() == 1);
    const auto& first = sim.mission_objectives().front();
    CHECK(first.key == "Evacuate");
    CHECK(first.hint == "pending");
    CHECK(first.comment == "complete");
    CHECK(sim.is_mission_objective_accomplished("EVACUATE"));
    sim.execute(cmd::RemoveMissionObjective{"eVaCuAtE"});
    CHECK_FALSE(sim.has_mission_objective("evacuate"));
    sim.execute(cmd::AddMissionObjective{"EVACUATE", "again", "new", false});
    REQUIRE(sim.mission_objectives().size() == 1);
    CHECK(sim.mission_objectives().front().comment == "again");
    CHECK_FALSE(sim.all_mission_objectives_accomplished());
}

TEST_CASE("sim mission: counters, injuries and triggers") {
    Simulation sim(trigger_map(), SimSetup{});
    Calls calls;
    calls.attach(sim);
    const ObjectId person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "P1", {200, 0, 0}, 0, kHostPlayer});
    sim.execute(cmd::InjurePerson{person, InjuryReason::Unknown});
    sim.tick();
    CHECK(calls.of(MissionCall::Kind::PersonInjured).size() == 1);
    CHECK(sim.mission_counter("injured persons") == 1);
    sim.execute(cmd::IncMissionCounter{"Injured Persons", 2});
    CHECK(sim.mission_counter("Injured Persons") == 3);
    sim.execute(cmd::SetMissionCounter{"Injured Persons", 10});
    CHECK(sim.mission_counter("Injured Persons") == 10);
    sim.execute(cmd::ResetMissionCounters{});
    CHECK(sim.mission_counter("Injured Persons") == 1);

    // Added to what is counted from the world: gone at the next tick. Others stay.
    sim.execute(cmd::IncMissionCounter{"Injured Persons", 2});
    sim.execute(cmd::IncMissionCounter{"Civil deaths", 2});
    sim.execute(cmd::IncMissionCounter{"rescued cats", 2});
    sim.tick();
    CHECK(sim.mission_counter("Injured Persons") == 1);
    CHECK(sim.mission_counter("Civil deaths") == 2);
    CHECK(sim.mission_counter("Rescued cats") == 2);

    calls.calls.clear();
    CHECK(sim.has_trigger("alarm_zone"));
    CHECK(sim.is_in_trigger("alarm_zone", {0, 0, 0}));
    CHECK_FALSE(sim.is_in_trigger("alarm_zone", {200, 0, 0}));
    sim.execute(cmd::SetPosition{person, {0, 0, 0}});
    ticks(sim, 3);
    const auto entered = calls.of(MissionCall::Kind::Trigger);
    REQUIRE(entered.size() == 3);
    CHECK(entered[0].name == "alarm_zone");
    CHECK(entered[0].object == person);
    CHECK(sim.is_triggering(person, "alarm_zone"));
    CHECK(sim.trigger_objects("alarm_zone", 0xFFu).size() == 1);

    sim.execute(cmd::SetTriggerActive{"alarm_zone", false});
    sim.tick();
    CHECK(sim.is_in_trigger("alarm_zone", {0, 0, 0}));
    CHECK_FALSE(sim.is_triggering(person, "alarm_zone"));
    CHECK(sim.trigger_objects("alarm_zone", 0xFFu).size() == 1);
    CHECK(calls.of(MissionCall::Kind::Trigger).size() == 3);
}

TEST_CASE("sim mission: smoke filters occupants by kind, height and optional target name") {
    auto map = trigger_map();
    auto smoke = map.entities.back();
    smoke.bounds = Aabb{{-50, -50, -50}, {50, 50, 50}};
    smoke.extra.properties.push_back({"flags", std::int32_t{4}});
    map.entities.back() = smoke;
    smoke.name = "named";
    smoke.reference = "visitor";
    smoke.extra.properties.back().value = std::int32_t{12};
    map.entities.push_back(smoke);
    Simulation sim(map, SimSetup{});
    Calls calls;
    calls.attach(sim);
    const auto visitor = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "Visitor", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "Other", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "v", "Visitor", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "Visitor", {0, 0, 500}, 0, kNoPlayer});
    sim.tick();
    const auto hits = calls.of(MissionCall::Kind::Trigger);
    REQUIRE(hits.size() == 3);
    CHECK(hits[0].name == "alarm_zone");
    CHECK(hits[1].name == "alarm_zone");
    CHECK(hits[2].name == "named");
    CHECK(hits[2].object == visitor);
}

TEST_CASE("sim mission: actions can be skipped and are reported when done") {
    Simulation sim(test::flat_map(), SimSetup{});
    Calls calls;
    calls.attach(sim);
    const ObjectId person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "P1", {0, 0, 0}, 0, kHostPlayer});

    calls.skip_actions = 1;
    sim.execute(cmd::MoveTo{person, {300, 0, 0}});
    ticks(sim, 40);
    CHECK(calls.of(MissionCall::Kind::PreAction).size() == 1);
    CHECK(calls.of(MissionCall::Kind::PostAction).empty());
    CHECK(sim.world().position(sim.world().slot(person)).x == doctest::Approx(0.0f));

    calls.calls.clear();
    calls.skip_actions = 0;
    sim.execute(cmd::MoveTo{person, {100, 0, 0}});
    ticks(sim, 200);
    const auto before = calls.of(MissionCall::Kind::PreAction);
    const auto after = calls.of(MissionCall::Kind::PostAction);
    REQUIRE(before.size() == 1);
    REQUIRE(after.size() == 1);
    CHECK(after[0].name == "EActionMove");
    CHECK(after[0].object == person);
}

TEST_CASE("sim mission: leaving a vehicle reports its id before and after the exit") {
    SimSetup setup;
    setup.units["ambulance"].passengers = 2;
    Simulation sim(test::flat_map(), setup);
    Calls calls;
    calls.attach(sim);
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "ambulance", "crew car", {}, 0, kHostPlayer});
    const auto person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "medic", "doctor", {}, 0, kHostPlayer});
    sim.execute(cmd::AddPassenger{car, person});
    REQUIRE(sim.world().mover(person)->vehicle == car);
    sim.execute(cmd::LeaveVehicle{person});
    ticks(sim, 3);
    CHECK_FALSE(sim.world().mover(person)->vehicle);
    for (auto kind : {MissionCall::Kind::PreAction, MissionCall::Kind::PostAction}) {
        const auto actions = calls.of(kind);
        REQUIRE(actions.size() == 1);
        CHECK(actions.front().name == "EActionLeaveCar");
        CHECK(actions.front().params[0] == static_cast<std::int32_t>(car.value));
    }
}

TEST_CASE("sim mission: equipment callbacks report the source and item") {
    SimSetup setup;
    setup.units["engine"].carries = model::kEquipFireHose;
    setup.units["engine"].object_flags = 1u << 19; // OF_HAS_HOSE
    Simulation sim(test::flat_map(), setup);
    Calls calls;
    calls.attach(sim);
    const auto engine = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "engine", "engine", {}, 0, kHostPlayer});
    const auto person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "firefighter", {}, 0, kHostPlayer});
    sim.execute(cmd::GetEquipment{person, engine, model::kEquipFireHose});
    ticks(sim, 3);
    REQUIRE(sim.equipment(person) == model::kEquipFireHose);
    for (auto kind : {MissionCall::Kind::PreAction, MissionCall::Kind::PostAction}) {
        const auto actions = calls.of(kind);
        REQUIRE(actions.size() == 1);
        CHECK(actions.front().name == "EActionGetEquipment");
        CHECK(actions.front().params[0] == static_cast<std::int32_t>(engine.value));
        CHECK(actions.front().params[1] == static_cast<std::int32_t>(model::kEquipFireHose));
    }
}

TEST_CASE("sim mission: nothing is called without an active mission") {
    Simulation sim(trigger_map(), SimSetup{});
    int count = 0;
    sim.set_mission_handler([&](const MissionCall&) { return ++count, 0; });
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "P1", {0, 0, 0}, 0, kHostPlayer});
    ticks(sim, 5);
    CHECK(count == 0);
}

TEST_CASE("sim camera: a script's move is timed, reported to the mission and read back") {
    SimSetup setup;
    setup.cameras.push_back({"cs1", {100, 200, 900}, 90.0f, 45.0f, 0.0f});
    Simulation sim(test::flat_map(), setup);
    Calls calls;
    calls.attach(sim);
    CHECK(sim.map_camera("CS1") != nullptr);
    CHECK(sim.map_camera("nope") == nullptr);

    const Vec3 forward = model::camera_forward(90.0f, 45.0f);
    sim.execute(cmd::CameraMove{{100, 200, 900}, forward, 2.0f, false, true});
    CHECK(sim.camera_moving());
    CHECK(sim.script_camera().move == 1);
    while (sim.time() < 1.0) {
        sim.tick();
    }
    CHECK(sim.camera_moving());
    CHECK(calls.of(MissionCall::Kind::CameraTransitionFinished).empty());
    while (sim.time() < 2.1) {
        sim.tick();
    }
    CHECK(!sim.camera_moving());
    CHECK(calls.of(MissionCall::Kind::CameraTransitionFinished).size() == 1);
    CHECK(sim.camera_eye().z == doctest::Approx(900.0f)); // scripts read back where they sent it
    while (sim.time() < 4.0) {
        sim.tick();
    }
    CHECK(calls.of(MissionCall::Kind::CameraTransitionFinished).size() == 1);

    // A move that is not asked to report stays silent.
    sim.execute(cmd::CameraMove{{0, 0, 500}, forward, 0.0f, false, false});
    sim.tick();
    CHECK(calls.of(MissionCall::Kind::CameraTransitionFinished).size() == 1);
}

TEST_CASE("sim camera: follow, turn and locks are the game's, and a cut-scene's end lets go") {
    Simulation sim(test::flat_map(), SimSetup{});
    sim.execute(cmd::SetMissionActive{true});
    const ObjectId unit = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "Unit1", {200, 0, 0}, 0, kHostPlayer});

    // A player's copy is refused.
    sim.execute(CommandMessage{kHostPlayer, cmd::CameraLock{model::kCameraLockAll, true}});
    CHECK(sim.script_camera().locks == 0);

    sim.execute(cmd::CameraLock{model::kCameraLockMove | model::kCameraLockZoom, true});
    sim.execute(cmd::CameraLock{model::kCameraLockMove, false});
    CHECK(sim.script_camera().locks == model::kCameraLockZoom);

    // The wheel's directions turn round one by one, for one player; unknown bits are dropped.
    sim.execute(CommandMessage{kHostPlayer, cmd::InvertWheel{1, true}});
    CHECK(sim.script_camera().inverted_wheel == 0);
    sim.execute(cmd::InvertWheel{0xff, true});
    CHECK(sim.script_camera().inverted_wheel == 3);
    sim.execute(cmd::InvertWheel{1, false});
    CHECK(sim.script_camera().inverted_wheel == 2);

    sim.execute(cmd::SetMissionCutscene{true});
    sim.execute(cmd::CameraFollow{unit, kNoObject, {}});
    sim.execute(cmd::CameraSpin{0.5f, 3.0f});
    CHECK(sim.script_camera().follow == unit.value);
    CHECK(sim.script_camera().spin_angle == doctest::Approx(3.0f));
    sim.execute(cmd::SetMissionCutscene{false});
    CHECK(sim.script_camera().follow == 0);
    CHECK(sim.script_camera().spin_rate == 0);

    // What is gone is not followed.
    sim.execute(cmd::CameraFollow{unit, unit, {}});
    sim.execute(cmd::Remove{unit});
    sim.tick();
    CHECK(sim.script_camera().follow == 0);
    CHECK(sim.script_camera().look_at == 0);
}

TEST_CASE("sim sound: music and ambient volumes are kept for the views") {
    Simulation sim(test::flat_map(), SimSetup{});
    sim.execute(cmd::PlayMusic{"7", 0.2f});
    sim.execute(cmd::SetMusicLevel{0.6f});
    CHECK(sim.script_audio().soundtrack == "7");
    CHECK(sim.script_audio().soundtrack_started == 1);
    CHECK(sim.script_audio().music_level == doctest::Approx(0.6f));
    sim.execute(cmd::SetMusicLevel{5.0f});
    CHECK(sim.script_audio().music_level == doctest::Approx(1.0f));

    sim.execute(cmd::SetAmbientVolume{"River01", 0.0f, false});
    sim.execute(cmd::SetAmbientVolume{"river01", 0.5f, false});
    sim.execute(cmd::SetAmbientVolume{"river01", 0.25f, true});
    REQUIRE(sim.script_audio().ambient.size() == 2);
    CHECK(sim.script_audio().ambient[0].volume == doctest::Approx(0.5f));
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    CHECK(snapshot.script_audio.ambient.size() == 2);
}

TEST_CASE("sim mission: a failed mission plays the failure sound and a line in the ticker") {
    Simulation sim(test::flat_map(), SimSetup{});
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::EndMission{static_cast<std::uint8_t>(MissionResult::Failed), "r", "too bad", 0.0f});
    REQUIRE(sim.sounds().size() == 1);
    CHECK(sim.sounds()[0].path == "mod:Audio/FX/misc/failed.wav");
    Snapshot snap;
    sim.write_snapshot(snap);
    sim.write_player(kHostPlayer, kNoObject, snap);
    REQUIRE(!snap.messages.empty());
    CHECK(snap.messages.back().text == "too bad");
}

TEST_CASE("sim camera: a script's camera call moves only the player it targets") {
    Simulation sim(test::flat_map(), SimSetup{});
    sim.execute(cmd::SetMissionActive{true});
    const PlayerId second{2};
    const Vec3 forward = model::camera_forward(0.0f, 30.0f);

    // Without a target the mission's player (the host) is meant.
    sim.execute(cmd::CameraMove{{10, 20, 300}, forward, 0.0f, false, false});
    // A named player's camera is theirs alone.
    sim.execute(cmd::CameraMove{{50, 60, 700}, forward, 0.0f, false, false, second});
    sim.execute(cmd::CameraLock{model::kCameraLockZoom, true, second});
    sim.tick();

    Snapshot host, other;
    sim.write_snapshot(host);
    other = host;
    sim.write_player(kHostPlayer, kNoObject, host);
    sim.write_player(second, kNoObject, other);
    CHECK(host.script_camera.eye.z == doctest::Approx(300.0f));
    CHECK(other.script_camera.eye.z == doctest::Approx(700.0f));
    CHECK(host.script_camera.locks == 0);
    CHECK(other.script_camera.locks == model::kCameraLockZoom);

    // A script that names a player reads that player's camera; the cut-scene is theirs, too.
    sim.set_camera_target(second);
    CHECK(sim.script_camera().eye.z == doctest::Approx(700.0f));
    sim.execute(cmd::SetMissionCutscene{true, second});
    sim.write_player(second, kNoObject, other);
    sim.write_player(kHostPlayer, kNoObject, host);
    CHECK(other.script_camera.cutscene);
    CHECK_FALSE(host.script_camera.cutscene);
    sim.execute(cmd::SetMissionCutscene{false});
    sim.write_player(second, kNoObject, other);
    CHECK_FALSE(other.script_camera.cutscene);
    sim.set_camera_target(kNoPlayer);
    CHECK(sim.script_camera().eye.z == doctest::Approx(300.0f));

    // A player nobody is refused.
    sim.execute(cmd::CameraMove{{0, 0, 1}, forward, 0.0f, false, false, PlayerId{999}});
    sim.write_player(kHostPlayer, kNoObject, host);
    CHECK(host.script_camera.eye.z == doctest::Approx(300.0f));
}

TEST_CASE("sim mission: list replacement and explicit clear abort started actions in queue order") {
    Simulation sim(test::flat_map(), SimSetup{});
    Calls calls;
    calls.attach(sim);
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "p", {}, 0, kHostPlayer});
    sim.execute(cmd::MoveTo{id, {800, 0, 0}});
    sim.execute(cmd::Wait{id, 9});
    sim.tick();
    sim.execute(cmd::Wait{id, 10, ActionInsert::Insert});
    sim.tick();
    REQUIRE(calls.of(MissionCall::Kind::AbortAction).empty());
    SUBCASE("replacement") { sim.execute(cmd::Wait{id, 8, ActionInsert::NewList}); }
    SUBCASE("clear") { sim.execute(cmd::ClearActions{id}); }
    sim.tick();
    const auto aborted = calls.of(MissionCall::Kind::AbortAction);
    REQUIRE(aborted.size() == 2);
    CHECK(aborted[0].name == "EActionWait");
    CHECK(aborted[1].name == "EActionMove");
}

TEST_CASE("sim mission: replace first posts even before startup and reuses an active turn") {
    Simulation sim(test::flat_map(), SimSetup{});
    Calls calls;
    calls.attach(sim);
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "p", {}, 0, kHostPlayer});
    sim.execute(cmd::Wait{id, 20});
    sim.execute(cmd::Wait{id, 10, ActionInsert::ReplaceFirst});
    sim.tick();
    CHECK(calls.of(MissionCall::Kind::PostAction).size() == 1);
    CHECK(calls.of(MissionCall::Kind::PreAction).size() == 1);
    sim.execute(cmd::Wait{id, 5, ActionInsert::ReplaceFirst});
    sim.tick();
    CHECK(calls.of(MissionCall::Kind::PostAction).size() == 2);
    CHECK(calls.of(MissionCall::Kind::PreAction).size() == 1);
    CHECK(calls.of(MissionCall::Kind::AbortAction).empty());
    REQUIRE(sim.world().mover(id)->actions.size() == 1);
    CHECK(sim.world().mover(id)->actions.front().value < 5);
}

TEST_CASE("sim mission: action callback responses never discard a replacement from the callback") {
    Simulation sim(SimSetup{});
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "p", {}, 0, kHostPlayer});
    sim.execute(cmd::SetMissionActive{true});
    MissionCall::Kind when = MissionCall::Kind::PreAction;
    SUBCASE("pre") { when = MissionCall::Kind::PreAction; }
    SUBCASE("post") { when = MissionCall::Kind::PostAction; }
    sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind != when) return 0;
        sim.execute(cmd::Wait{id, 12, ActionInsert::NewList});
        return 1;
    });
    sim.execute(cmd::Wait{id, 0});
    sim.tick();
    REQUIRE(sim.world().mover(id)->actions.size() == 1);
    CHECK(sim.world().mover(id)->actions.front().value == 12);
}

TEST_CASE("sim mission: post skip keeps a departing owner until completion is accepted") {
    Simulation sim(SimSetup{});
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "p", {}, 0, kHostPlayer});
    int posts = 0;
    sim.set_mission_handler([&](const MissionCall& call) {
        return call.kind == MissionCall::Kind::PostAction && ++posts == 1 ? 1 : 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    SUBCASE("delete owner") { sim.execute(cmd::DeleteOwner{id}); }
    SUBCASE("return to base") { sim.execute(cmd::ReturnToBase{id}); }
    sim.tick();
    REQUIRE(sim.world().exists(id));
    CHECK(posts == 1);
    sim.tick();
    CHECK(posts == 2);
    CHECK_FALSE(sim.world().exists(id));
}

TEST_CASE("sim mission: a disappearance has one pre and one post around its delay") {
    Simulation sim(SimSetup{});
    Calls calls;
    calls.attach(sim);
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "p", {}, 0, kHostPlayer});
    sim.execute(cmd::DeleteOwner{id, ActionInsert::NewList, 1.5f * sim.dt()});
    sim.tick();
    REQUIRE(sim.world().exists(id));
    const auto pre = calls.of(MissionCall::Kind::PreAction);
    REQUIRE(pre.size() == 1);
    CHECK(pre.front().name == "EActionDisappear");
    CHECK(calls.of(MissionCall::Kind::PostAction).empty());
    sim.tick();
    CHECK_FALSE(sim.world().exists(id));
    CHECK(calls.of(MissionCall::Kind::PreAction).size() == 1);
    const auto post = calls.of(MissionCall::Kind::PostAction);
    REQUIRE(post.size() == 1);
    CHECK(post.front().name == "EActionDisappear");
}

TEST_CASE("sim mission: action names distinguish variants with shared simulation logic") {
    using T = Action::Type;
    const auto name = [](T type, auto mode) {
        Action a{};
        a.type = type;
        a.mode = static_cast<std::uint8_t>(mode);
        return action_class_name(a);
    };
    CHECK(name(T::Wait, cmd::WaitKind::Scout) == "EActionScout");
    CHECK(name(T::Extinguish, ExtinguishMode::Hand) == "EActionExtinguish");
    CHECK(name(T::Extinguish, ExtinguishMode::Cannon) == "EActionCannonExtinguish");
    CHECK(name(T::Extinguish, ExtinguishMode::Air) == "EActionAirExtinguish");
    CHECK(name(T::Arrest, 0) == "EActionArrestPerson");
    CHECK(name(T::Arrest, 1) == "EActionLinkPerson");
    CHECK(name(T::Release, 0) == "EActionUnlinkPerson");
    CHECK(name(T::Release, 1) == "EActionUnfastenPerson");
    CHECK(name(T::Throw, ThrowKind::Grenade) == "EActionThrow");
    CHECK(name(T::Throw, ThrowKind::Stone) == "EActionThrowStone");
    CHECK(name(T::Throw, ThrowKind::Molotov) == "EActionThrowMolotov");
    CHECK(name(T::Order, OrderKind::Follow) == "EActionFindPath");
    CHECK(name(T::SwitchAnim, 0) == "EActionSwitchAnim");
    CHECK(name(T::SwitchAnim, 1) == "EActionInterruptAnim");
    CHECK(name(T::SwitchAnim, 2) == "EActionInterruptAnim");
}

TEST_CASE("native mission conditions: require every positive and give a simultaneous loss priority") {
    auto map = trigger_map();
    map.conditions = {{true, "persons", ">=", 1, true, "Find someone"},
                      {true, "vehicles", "==", 1, true, "Bring a vehicle"},
                      {false, "houses", ">", 0, true, "No buildings"}};
    for (bool lose : {false, true}) {
        Simulation sim(map, SimSetup{});
        CHECK_FALSE(sim.mission_default_logic(true));
        CHECK_FALSE(sim.mission_default_logic(false));
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "one", {}, 0, kNoPlayer});
        sim.tick();
        CHECK(sim.mission_status().result == MissionResult::Running);
        CHECK(sim.is_mission_objective_accomplished("Find someone"));
        if (lose) sim.execute(cmd::Spawn{ObjectKind::House, "", "house", {}, 0, kNoPlayer});
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "car", {}, 0, kNoPlayer});
        for (int i = 0; i < 5; ++i) sim.tick();
        CHECK(sim.mission_default_logic(true));
        CHECK(sim.mission_default_logic(false) == lose);
        CHECK(sim.mission_status().result == (lose ? MissionResult::Failed : MissionResult::Succeeded));
        if (lose) CHECK(sim.mission_status().fail_reason == "No buildings");
    }
}

TEST_CASE("sim mission: commands run from OnUnitSelected keep their events") {
    Simulation sim(SimSetup{});
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "p", {}, 0, kHostPlayer});
    sim.execute(cmd::SetSelectable{id, true});
    sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind == MissionCall::Kind::UnitSelected) {
            sim.execute(cmd::Spawn{ObjectKind::Person, "", "inner", {}, 0, kNoPlayer});
        }
        return 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    sim.tick();
    sim.execute(CommandMessage{kHostPlayer, cmd::SetSelected{id, true}});
    sim.tick();
    REQUIRE(sim.world().find_by_name("inner"));
    CHECK(std::ranges::count_if(sim.events(), [](const Event& e) {
              return std::holds_alternative<event::Spawned>(e);
          }) == 1);
}

TEST_CASE("sim mission: cutscene pauses running timers while allowing new cutscene timers") {
    Simulation sim(SimSetup{});
    std::vector<std::string> fired;
    sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind == MissionCall::Kind::Timer) fired.push_back(call.name);
        return 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::StartMissionTimer{"before", 0.25f, false, false});
    sim.tick();
    sim.execute(cmd::SetMissionCutscene{true, kHostPlayer});
    sim.execute(cmd::StartMissionTimer{"during", 0.15f, false, false});
    for (int i = 0; i < 6; ++i) sim.tick();
    CHECK(fired == std::vector<std::string>{"during"});
    sim.execute(cmd::SetMissionCutscene{false, kHostPlayer});
    for (int i = 0; i < 6; ++i) sim.tick();
    CHECK(fired == std::vector<std::string>{"during", "before"});
}

TEST_CASE("sim mission: compute_mission_scoring evaluates legacy map scoring rows") {
    auto map = std::make_shared<model::Map>();
    map->legacy_scoring.valid = true;
    map->legacy_scoring.injuries = {0, 4, 2};
    map->legacy_scoring.deaths = {0, 2, 2};
    map->legacy_scoring.burnt_houses = {0, 2, 0};
    map->legacy_scoring.burnt_vehicles = {0, 2, 0};
    map->legacy_scoring.burnt_objects = {0, 2, 0};
    map->legacy_scoring.minutes = {0, 10, 0};
    map->legacy_scoring.budget = {0, 1000, 0};

    SimSetup setup;
    setup.money = 1000;
    Simulation sim(*map, setup);
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::IncMissionCounter{"Person injuries", 2});
    sim.execute(cmd::SetMoney{500});
    const MissionScoring sc = sim.compute_mission_scoring(0.8f);
    CHECK(sc.person_result == doctest::Approx(0.75f));
    CHECK(sc.budget_result == doctest::Approx(0.5f));
    CHECK(sc.efficiency == doctest::Approx(0.6f));
}

TEST_CASE("sim mission: triggers and timers precede script update and state") {
    using Kind = MissionCall::Kind;
    Simulation sim(trigger_map(), SimSetup{});
    std::vector<Kind> calls;
    std::vector<std::string> timers;
    sim.set_mission_handler([&](const MissionCall& call) {
        calls.push_back(call.kind);
        if (call.kind == Kind::Timer) {
            timers.push_back(call.name);
            if (call.name == "alpha") sim.execute(cmd::StopMissionTimer{"beta"});
        }
        return 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "visitor", {}, 0, kHostPlayer});
    sim.execute(cmd::Wait{id, 1});
    for (const char* name : {"gamma", "beta", "alpha"}) {
        sim.execute(cmd::StartMissionTimer{name, sim.dt()});
    }
    sim.tick();
    const std::vector<Kind> expected{Kind::Trigger, Kind::PreAction, Kind::Timer, Kind::Timer,
                                     Kind::Update, Kind::State};
    CHECK(calls == expected);
    const std::vector<std::string> fired{"alpha", "gamma"};
    CHECK(timers == fired);
    ticks(sim, 9);
    CHECK(std::count(calls.begin(), calls.end(), Kind::State) == 10);
}

TEST_CASE("sim mission: cutscene holds prior timers independently of explicit pauses") {
    Simulation sim(test::flat_map(), SimSetup{});
    Calls calls;
    calls.attach(sim);
    sim.execute(cmd::StartMissionTimer{"old", 4 * sim.dt(), true});
    sim.execute(cmd::StartMissionTimer{"paused", sim.dt(), false, true});
    sim.execute(cmd::SetMissionTimerPaused{"paused", true});
    ticks(sim, 2);
    sim.execute(cmd::SetMissionCutscene{true});
    sim.execute(cmd::StartMissionTimer{"inside", 2 * sim.dt()});
    ticks(sim, 6);
    auto fired = calls.of(MissionCall::Kind::Timer);
    REQUIRE(fired.size() == 1);
    CHECK(fired.front().name == "inside");
    CHECK(sim.mission_timer_left("old") == doctest::Approx(2 * sim.dt()));
    sim.execute(cmd::SetMissionCutscene{false});
    ticks(sim, 2);
    fired = calls.of(MissionCall::Kind::Timer);
    REQUIRE(fired.size() == 2);
    CHECK(fired.back().name == "old");
    CHECK(sim.is_mission_timer_started("paused"));
}

TEST_CASE("sim mission: wrecks hold the named patient until freed") {
    auto map = test::flat_map();
    model::MapObject wreck;
    wreck.kind = model::MapObjectKind::Vehicle;
    wreck.id = 1;
    wreck.object_flags = 17 | 2048; // enclosed, transportable and recoverable by crane
    wreck.linked_object = "driver";
    wreck.position = {300, 150, 0};
    map.objects.push_back(wreck);
    wreck.id = 2;
    map.objects.push_back(wreck); // duplicate link must not steal the patient
    wreck.id = 3;
    wreck.linked_object = "missing";
    map.objects.push_back(wreck);
    model::MapObject driver;
    driver.kind = model::MapObjectKind::Person;
    driver.id = 4;
    driver.name = "Driver";
    map.objects.push_back(driver);

    Simulation sim(map, SimSetup{});
    const auto& world = sim.world();
    const ObjectId car{1}, patient{4};
    const auto slot = world.slot(patient);
    REQUIRE(world.mover(patient));
    REQUIRE(world.mover(car));
    CHECK(world.mover(car)->enclosed_person == patient);
    CHECK(world.mover(patient)->vehicle == car);
    CHECK(world.position(slot) == wreck.position);
    CHECK((world.flags(slot) & (kHidden | kInVehicle)) == (kHidden | kInVehicle));
    CHECK_FALSE(world.mover(ObjectId{2})->enclosed_person);
    CHECK_FALSE(world.mover(ObjectId{3})->enclosed_person);
    CHECK((sim.object_flags(ObjectId{3}) & 17u) == 16u);
    CHECK((sim.object_flags(ObjectId{3}) & 2048u) != 0);
    CHECK((sim.object_flags(car) & 17u) == 17u);
    sim.execute(cmd::RemoveEnclosedPerson{car});
    CHECK((sim.object_flags(car) & 17u) == 16u);
    CHECK((sim.object_flags(car) & 2048u) != 0);
    CHECK_FALSE(world.mover(patient)->vehicle);
    CHECK((world.flags(slot) & (kHidden | kInVehicle)) == 0);
    sim.execute(cmd::SetEnclosedPerson{ObjectId{2}, patient});
    CHECK(world.mover(patient)->vehicle == ObjectId{2});
}

TEST_CASE("sim mission: trigger boundary contact and complete enclosure do not count") {
    auto map = trigger_map();
    auto tiny = map.entities.back();
    tiny.name = "tiny";
    tiny.area = model::MapPolygon{{{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}}, {}, {}};
    map.entities.push_back(tiny);
    Simulation sim(map, SimSetup{});
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "visitor", {}, 0, kNoPlayer});
    const auto* m = sim.world().mover(id);
    REQUIRE(m);
    const float extent = m->params.length > 0 && m->params.width > 0
                             ? m->params.length / 2 : sim.world().radius_xy(m->slot);
    REQUIRE(extent > 1);
    CHECK_FALSE(sim.is_triggering(id, "tiny"));
    sim.execute(cmd::SetPosition{id, {50 + extent, 0, 0}});
    CHECK_FALSE(sim.is_triggering(id, "alarm_zone"));
    sim.execute(cmd::SetPosition{id, {49 + extent, 0, 0}});
    CHECK(sim.is_triggering(id, "alarm_zone"));
}

TEST_CASE("sim mission: interval remainder and replacing a firing single timer") {
    Simulation sim(SimSetup{});
    std::vector<int> intervals;
    std::vector<int> singles;
    int step = 0;
    sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind != MissionCall::Kind::Timer) return 0;
        CHECK(sim.is_mission_timer_started(call.name));
        if (call.name == "interval") {
            intervals.push_back(step);
        } else {
            singles.push_back(step);
            if (singles.size() == 1) sim.execute(cmd::StartMissionTimer{"once", 2 * sim.dt()});
        }
        return 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::StartMissionTimer{"interval", 1.5f * sim.dt(), true, false});
    sim.execute(cmd::StartMissionTimer{"once", sim.dt()});
    for (step = 1; step <= 6; ++step) sim.tick();
    const std::vector<int> due{2, 3, 5, 6};
    const std::vector<int> replaced{1, 3};
    CHECK(intervals == due);
    CHECK(singles == replaced);
    CHECK_FALSE(sim.is_mission_timer_started("once"));
}

TEST_CASE("sim mission: physics clock boundaries at nonstandard tick rates") {
    for (const int rate : {25, 60}) {
        SimSetup setup;
        setup.tick_rate = rate;
        Simulation sim(setup);
        Calls calls;
        calls.attach(sim);
        sim.execute(cmd::StartMissionTimer{"sample", .01f, false, true});
        ticks(sim, rate - 1);
        CHECK(sim.is_mission_timer_started("sample"));
        sim.tick();
        CHECK_FALSE(sim.is_mission_timer_started("sample"));
    }
}

TEST_CASE("sim mission: physics clock samples whole seconds and catches up after pause") {
    for (const bool pause : {false, true}) {
        Simulation sim(SimSetup{});
        std::vector<int> game, physics;
        sim.set_mission_handler([&](const MissionCall& call) {
            if (call.kind == MissionCall::Kind::Timer) {
                (call.name == "game" ? game : physics).push_back(static_cast<int>(sim.tick_count()));
            }
            return 0;
        });
        sim.execute(cmd::SetMissionActive{true});
        ticks(sim, 15);
        sim.execute(cmd::StartMissionTimer{"game", 0.75f, true, false});
        sim.execute(cmd::StartMissionTimer{"physics", 0.75f, true, true});
        for (int step = 16; step <= 65; ++step) {
            if (pause && (step == 18 || step == 42)) {
                for (const auto* name : {"game", "physics"}) {
                    sim.execute(cmd::SetMissionTimerPaused{name, step == 18});
                }
            }
            sim.tick();
        }
        const std::vector<int> expected_game = pause ? std::vector<int>{54} : std::vector<int>{30, 45, 60};
        const std::vector<int> expected_physics = pause ? std::vector<int>{42, 42, 60} : std::vector<int>{20, 40, 60};
        CHECK(game == expected_game);
        CHECK(physics == expected_physics);
    }
}

TEST_CASE("sim mission: rescue dogs keep squad drain but count as animal casualties") {
    SimSetup setup;
    auto& dog = setup.units["dog"].person.emplace();
    dog.role = static_cast<int>(PersonRole::Squad);
    dog.rescue_dog = true;
    Simulation sim(setup);
    Calls calls;
    calls.attach(sim);
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "dog", "", {}, 0, kHostPlayer});
    sim.execute(cmd::SetObjectFlags{id, 32});
    sim.execute(cmd::InjurePerson{id, InjuryReason::Fire});
    ticks(sim, 20);
    const auto* p = sim.persons().find(id);
    REQUIRE(p);
    CHECK(p->life == doctest::Approx(998));
    CHECK(p->injured_drain == 2);
    CHECK(sim.mission_counter("Squads") == 1);
    CHECK(sim.mission_counter("Animals") == 0);
    CHECK(sim.mission_counter("Injured Persons") == 0);
    CHECK(sim.mission_counter("Injured Squads") == 0);
    CHECK(sim.mission_counter("Animal injuries") == 1);
    CHECK(sim.mission_counter("Squad injuries") == 0);
    CHECK(sim.mission_counter("Person injuries") == 0);
    CHECK(calls.of(MissionCall::Kind::PersonInjured).size() == 1);
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(id));
    CHECK((snap.find(id)->flags & kAnimalCasualty) != 0);

    sim.execute(cmd::SetPersonValue{id, PersonValue::Life, 0.05f});
    sim.tick();
    CHECK(p->comatose());
    CHECK(p->life == -30);
    CHECK(calls.of(MissionCall::Kind::PersonKilled).empty());
    sim.tick();
    CHECK(p->dead);
    CHECK(calls.of(MissionCall::Kind::PersonKilled).size() == 1);
    CHECK(sim.mission_counter("Dead Animals") == 1);
    CHECK(sim.mission_counter("Dead Persons") == 0);
    CHECK(sim.mission_counter("Animal deaths") == 1);
    CHECK(sim.mission_counter("Squad deaths") == 0);
    CHECK(sim.mission_counter("Person deaths") == 0);
    CHECK(sim.mission_counter("PickableAnimal") == 0);

    const auto civilian = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "civilian", "", {}, 0, kNoPlayer});
    sim.execute(cmd::KillPerson{civilian, InjuryReason::Energy});
    sim.tick();
    CHECK(sim.mission_counter("Person injuries") == 1);
    CHECK(sim.mission_counter("Person deaths") == 1);
    CHECK(sim.mission_counter("Dead Persons") == 1);
}

TEST_CASE("sim mission: interrupting jump pad placement reports the equipment in hand") {
    SimSetup setup;
    setup.units["house"].jumppad_target = Vec3{};
    Simulation sim(setup);
    Calls calls;
    calls.attach(sim);
    const auto house = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "house", {}, {}, 0, kNoPlayer});
    const auto worker = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "worker", {}, {}, 0, kNoPlayer});
    sim.execute(cmd::SetEquipment{worker, model::kEquipJumppad});
    sim.execute(cmd::UseEquipment{worker, house, 0, {}});
    sim.tick();
    sim.execute(cmd::ClearActions{worker});
    sim.tick();
    const auto aborted = calls.of(MissionCall::Kind::AbortAction);
    REQUIRE(aborted.size() == 1);
    CHECK(aborted.front().name == "EActionUseEquipment");
    CHECK(aborted.front().params[2] == model::kEquipJumppad);
    CHECK(sim.equipment(worker) == model::kEquipJumppad);
    CHECK_FALSE(sim.house_jumppad(house));
}

TEST_CASE("mission counters see slot reuse, live flag edits and signed offsets in one tick") {
    SimSetup setup;
    setup.units["usable"].object_flags = 4;
    setup.units["plain"] = {};
    Simulation sim(setup);
    sim.execute(cmd::SetMissionActive{true});
    const auto add = [&](const char* prototype) {
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, prototype, "", {}, 0, kNoPlayer});
        return id;
    };
    const auto first = add("plain");
    const auto last = add("usable");
    const auto check = [&](int expected) {
        CHECK(sim.mission_counter("Usable nb objects") == expected);
        CHECK(sim.mission_counter_positive("USABLE NB OBJECTS") == (expected > 0));
    };
    check(1);
    sim.execute(cmd::Remove{first}); // the usable object moves into the old plain slot
    check(1);
    sim.execute(cmd::SetHidden{last, true});
    check(0);
    sim.execute(cmd::SetHidden{last, false});
    check(1);
    sim.execute(cmd::ChangePrototype{last, "plain"});
    check(0);
    sim.execute(cmd::SetObjectFlags{last, 4});
    check(1);
    sim.execute(cmd::IncMissionCounter{"usable nb objects", -1});
    check(0);
    add("usable"); // the first match alone would still leave the adjusted count at zero
    check(1);
    sim.execute(cmd::SetMissionCounter{"usable nb objects", std::numeric_limits<int>::max()});
    add("usable");
    check(std::numeric_limits<int>::min());
    sim.execute(cmd::SetMissionCounter{std::string(100, 'A'), 2});
    CHECK(sim.mission_counter_positive(std::string(100, 'a')));
}

TEST_CASE("sim auto gates: gate_ triggers open and close matching gates by filter") {
    model::Map map;
    auto add_trigger = [&](std::uint32_t id, const char* name, float cx, int flags) {
        model::MapEntity e;
        e.kind = model::MapEntityKind::Trigger;
        e.id = id;
        e.name = name;
        e.area = model::MapPolygon{{{cx - 100, -100, 0}, {cx + 100, -100, 0}, {cx + 100, 100, 0}, {cx - 100, 100, 0}},
                                   {},
                                   {}};
        e.extra.set("flags", flags);
        map.entities.push_back(std::move(e));
    };
    // Two triggers sharing one name (case-insensitive vs object) with SquadVehicle filter (0x10).
    add_trigger(1, "gate_Pol3", 0, 16);
    add_trigger(2, "gate_pol3", 300, 16);

    model::MapObject gate;
    gate.kind = model::MapObjectKind::Object;
    gate.id = 10;
    gate.name = "gate_pol3";
    gate.prototype = "gate_proto";
    gate.position = {150, 0, 0};
    map.objects.push_back(gate);

    // Unrelated prop sharing the name without open/close animations must be ignored.
    model::MapObject switch_box;
    switch_box.kind = model::MapObjectKind::Object;
    switch_box.id = 11;
    switch_box.name = "gate_pol3";
    switch_box.prototype = "box_proto";
    switch_box.position = {160, 40, 0};
    map.objects.push_back(switch_box);

    SimSetup setup;
    setup.freeplay = true; // no mission script running
    setup.units["gate_proto"].animations = {"open", "close"};
    setup.units["box_proto"] = {};
    setup.units["fire_truck"].type = model::vehicle_type::kTlf;
    setup.units["civil_car"].type = model::vehicle_type::kTaxi;

    Simulation sim(map, setup);
    const ObjectId gate_id{10};
    const ObjectId box_id{11};

    // Civilian vehicle in the SquadVehicle trigger does not open the gate.
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "civil_car", "civ", {0, 0, 0}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.world().anim_state(gate_id).animation.empty());

    // Squad vehicle entering the first trigger opens the gate (and ignores the switch box).
    const ObjectId truck = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "fire_truck", "tlf", {0, 0, 0}, 0, PlayerId{1}});
    sim.tick();
    CHECK(sim.world().anim_state(gate_id).animation == "open");
    CHECK(sim.world().anim_state(box_id).animation.empty());

    // Moving to the second trigger of the same name keeps it open.
    sim.execute(cmd::SetPosition{truck, {300, 0, 0}});
    sim.tick();
    CHECK(sim.world().anim_state(gate_id).animation == "open");

    // Leaving both triggers closes the gate.
    sim.execute(cmd::SetPosition{truck, {800, 0, 0}});
    sim.tick();
    CHECK(sim.world().anim_state(gate_id).animation == "close");
}
