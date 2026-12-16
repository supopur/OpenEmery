// Mission state (objectives, timers, countdown, counters) and map triggers in oe::sim.
#include "sim_test_maps.hpp"
#include "oe/model/map.hpp"
#include "oe/sim/commands.hpp"
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <vector>

using namespace oe;
using namespace oe::sim;

TEST_CASE("sim mission: objectives, timers, countdown, counters, and triggers") {
    model::Map map = test::flat_map();
    model::MapEntity trig;
    trig.kind = model::MapEntityKind::Trigger;
    trig.name = "alarm_zone";
    trig.area = model::MapPolygon{{{-50, -50, 0}, {50, -50, 0}, {50, 50, 0}, {-50, 50, 0}}, {}, {}};
    map.entities.push_back(trig);

    Simulation sim(map, SimSetup{});
    std::vector<Simulation::MissionCallback> callbacks;
    sim.set_mission_handler([&](const Simulation::MissionCallback& cb) { callbacks.push_back(cb); });

    // Objectives
    sim.execute(cmd::AddMissionObjective{"OBJ_A", "comment_a", "hint_a", true});
    sim.execute(cmd::AddMissionObjective{"OBJ_B", "", "", false});
    sim.tick();
    CHECK(sim.has_mission_objective("OBJ_A"));
    CHECK_FALSE(sim.all_mission_objectives_accomplished());

    sim.execute(cmd::SetMissionObjectiveState{"OBJ_A", true, false});
    sim.execute(cmd::SetMissionObjectiveState{"OBJ_B", true, false});
    sim.tick();
    CHECK(sim.is_mission_objective_accomplished("OBJ_A"));
    CHECK(sim.all_mission_objectives_accomplished());

    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.mission_objectives.size() == 2);

    sim.execute(cmd::RemoveMissionObjective{"OBJ_A"});
    sim.tick();
    CHECK_FALSE(sim.has_mission_objective("OBJ_A"));
    sim.execute(cmd::RemoveAllMissionObjectives{});
    sim.tick();
    CHECK(sim.mission_objectives().empty());

    // Timers (single & interval, pause & resume)
    sim.execute(cmd::StartMissionTimer{"single", 0.10f, false, false}); // 2 ticks at 20 Hz
    sim.execute(cmd::StartMissionTimer{"repeat", 0.10f, true, false});
    sim.tick();
    CHECK(sim.is_mission_timer_started("single"));
    sim.execute(cmd::SetMissionTimerPaused{"repeat", true});
    sim.tick();
    CHECK(callbacks.size() == 1);
    CHECK(callbacks[0].kind == Simulation::MissionCallback::Kind::Timer);
    CHECK(callbacks[0].name == "single");
    CHECK_FALSE(sim.is_mission_timer_started("single"));

    callbacks.clear();
    sim.execute(cmd::SetMissionTimerPaused{"repeat", false});
    sim.tick();
    sim.tick();
    CHECK(callbacks.size() == 1);
    CHECK(callbacks[0].name == "repeat");
    sim.execute(cmd::StopMissionTimer{"repeat"});
    sim.tick();
    CHECK_FALSE(sim.is_mission_timer_started("repeat"));

    // Countdown
    callbacks.clear();
    sim.execute(cmd::SetMissionCountdownColor{{1.0f, 0.0f, 0.0f}});
    sim.execute(cmd::StartMissionCountdown{2});
    for (int i = 0; i < 40; ++i) {
        sim.tick();
    }
    CHECK_FALSE(sim.mission_countdown().active);
    CHECK(sim.mission_countdown().remaining_seconds == 0);
    CHECK(sim.mission_countdown().color.x == doctest::Approx(1.0f));
    REQUIRE(callbacks.size() == 1);
    CHECK(callbacks[0].kind == Simulation::MissionCallback::Kind::CountDownEnded);

    // Counters
    const ObjectId person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "P1", {200, 0, 0}, 0, kHostPlayer});
    sim.execute(cmd::InjurePerson{person, InjuryReason::Other, 100.0f});
    sim.execute(cmd::IncMissionCounter{"Injured Persons", 2});
    sim.tick();
    CHECK(sim.mission_counter("Injured Persons") == 3);
    sim.execute(cmd::SetMissionCounter{"Injured Persons", 10});
    sim.tick();
    CHECK(sim.mission_counter("Injured Persons") == 10);

    // Triggers
    callbacks.clear();
    CHECK(sim.is_in_trigger("alarm_zone", {0, 0, 0}));
    CHECK_FALSE(sim.is_in_trigger("alarm_zone", {200, 0, 0}));
    sim.execute(cmd::SetPosition{person, {0, 0, 0}});
    sim.tick();
    REQUIRE(callbacks.size() == 1);
    CHECK(callbacks[0].kind == Simulation::MissionCallback::Kind::Trigger);
    CHECK(callbacks[0].name == "alarm_zone");
    CHECK(callbacks[0].object == person);
    CHECK(sim.trigger_objects("alarm_zone", 0x0Fu).size() == 1);

    sim.execute(cmd::SetTriggerActive{"alarm_zone", false});
    sim.tick();
    CHECK_FALSE(sim.is_in_trigger("alarm_zone", {0, 0, 0}));
}
