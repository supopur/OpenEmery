// Script-less freeplay director (oe::sim::Simulation, Specs/fp_params_*.xml).
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup make_freeplay_setup(std::uint32_t seed, float initial_wait = 0.0f, float freq_factor = 1.0f) {
    static const model::FireMaterials kMats{{
        [] {
            model::FireMaterial m;
            m.name = "WoodCrate";
            m.ignition_heat = 2000.0f;
            m.heat_output = 1000.0f;
            m.burn_time = 60.0f;
            m.growth_time = 10.0f;
            m.cooling = 20.0f;
            return m;
        }(),
    }};
    model::FirePrototype crate;
    crate.children.push_back(
        {"FireObject", 1, {0, 0, 0}, 60.0f, 600.0f, "WoodCrate", false, false, std::nullopt});

    model::FreeplayParams fp;
    fp.seed = seed;
    fp.min_duration_between_events = 1.0f;
    fp.max_idle_duration = 0.5f;
    fp.initial_event_wait_duration = initial_wait;
    fp.global_event_frequency_factor = freq_factor;
    fp.rating.upper_limit_hard = 50.0f;

    model::FreeplayEventDef fire_ev;
    fire_ev.name = "EFPRandomFire";
    fire_ev.enabled = true;
    fire_ev.average_frequency = 2.0f;
    fire_ev.worth = 120;
    fire_ev.supervisor_start = "ID_SUPERV_EVENT33";
    fp.events.push_back(fire_ev);

    SimSetup setup;
    setup.freeplay = true;
    setup.freeplay_params = fp;
    setup.fire.materials = &kMats;
    setup.fire.prototypes["crate.e4p"] = crate;
    return setup;
}

} // namespace

TEST_CASE("sim freeplay: director spawns events deterministically, respects pause/limits, and does not dispatch units") {
    Simulation sim(make_freeplay_setup(1234, 0.5f, 0.0f));
    const ObjectId crate = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "crate_1", {0, 0, 0}, 0, kNoPlayer});
    const ObjectId player_unit = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "engine.e4p", "engine_1", {500, 0, 0}, 0, kHostPlayer});
    sim.tick();

    // Frequency factor 0 suppresses events even after initial wait.
    for (int i = 0; i < 30; ++i) {
        sim.tick();
    }
    CHECK(sim.freeplay_events().empty());
    CHECK(!sim.fire().is_burning(crate));

    // Enabling frequency spawns EFPRandomFire and ignites the crate without moving player units.
    sim.execute(cmd::SetEventFrequency{1.0f});
    for (int i = 0; i < 20 && sim.freeplay_events().empty(); ++i) {
        sim.tick();
    }
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events()[0].type == "EFPRandomFire");
    CHECK(sim.freeplay_events()[0].target == crate);
    CHECK(sim.fire().is_burning(crate));
    // The messages panel's task list has it, open, from the time of day it began.
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks()[0].id == sim.freeplay_events()[0].id);
    CHECK(sim.freeplay_tasks()[0].type == "EFPRandomFire");
    CHECK(sim.freeplay_tasks()[0].state == TaskState::Open);
    CHECK(sim.freeplay_tasks()[0].started <= sim.time_of_day());
    CHECK(sim.freeplay_tasks()[0].started >= sim.time_of_day() - 1.0);

    const Mover* unit_mover = sim.world().mover(player_unit);
    REQUIRE(unit_mover != nullptr);
    CHECK(unit_mover->actions.empty());
    CHECK(sim.world().position(unit_mover->slot).x == doctest::Approx(500.0f));

    // Extinguishing the crate auto-completes the event and awards its worth.
    sim.execute(cmd::StopBurning{crate, {}});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == 120);
    // The task stays, complete, with its points; snapshots carry the list and the free play flag.
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks()[0].state == TaskState::Complete);
    CHECK(sim.freeplay_tasks()[0].points == 120);
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.freeplay);
    REQUIRE(snap.freeplay_tasks);
    CHECK(*snap.freeplay_tasks == sim.freeplay_tasks());
}

TEST_CASE("sim freeplay: the time of day scales how often events come") {
    SimSetup setup = make_freeplay_setup(7);
    model::FreeplayTimezone night;
    night.start_seconds = 21.0f * 3600.0f;
    night.factors["arsonist"] = 0.0f;
    night.factors["vehicletraffic"] = 0.5f;
    model::FreeplayTimezone day;
    day.start_seconds = 6.0f * 3600.0f;
    setup.freeplay_params->timezones = {day, night};
    setup.freeplay_params->events.front().name = "EFPArsonist";

    setup.freeplay_params->start_time_seconds = 2.0f * 3600.0f; // before the first block: the night one
    Simulation at_night(setup);
    for (int i = 0; i < 200; ++i) {
        at_night.tick();
    }
    CHECK(at_night.freeplay_events().empty());

    setup.freeplay_params->start_time_seconds = 12.0f * 3600.0f;
    Simulation at_noon(setup);
    for (int i = 0; i < 200 && at_noon.freeplay_events().empty(); ++i) {
        at_noon.tick();
    }
    CHECK(!at_noon.freeplay_events().empty());
}

TEST_CASE("sim freeplay: the weather walks the climate's chain") {
    SimSetup setup = make_freeplay_setup(3, 0.0f, 0.0f);
    model::FreeplayWeather fair;
    fair.name = "fair";
    fair.min_seconds = fair.max_seconds = 2.0f;
    fair.next = {{"missing", 5.0f}, {"rain", 1.0f}};
    model::FreeplayWeather rain;
    rain.name = "rain";
    rain.min_seconds = rain.max_seconds = 2.0f;
    rain.rain = 0.5f;
    rain.change_seconds = 15.0f;
    rain.next = {{"fair", 1.0f}};
    setup.freeplay_params->climate = {rain, fair};
    setup.freeplay_params->initial_weather = "fair";

    Simulation sim(setup);
    sim.tick();
    CHECK(sim.weather().name == "fair");
    for (int i = 0; i < 2 * setup.tick_rate + 2; ++i) {
        sim.tick();
    }
    CHECK(sim.weather().name == "rain");
    CHECK(sim.weather().rain == doctest::Approx(0.5f));
    CHECK(sim.weather().change_seconds == doctest::Approx(15.0f));
    for (int i = 0; i < 2 * setup.tick_rate + 2; ++i) {
        sim.tick();
    }
    CHECK(sim.weather().name == "fair");
}

TEST_CASE("sim freeplay: a challenge ends when the city is far past the limit") {
    SimSetup setup = make_freeplay_setup(11, 0.0f, 0.0f);
    setup.freeplay_params->rating.upper_limit_hard = 5.0f;
    setup.freeplay_params->rating.challenge_abort_rating_difference = 10.0f;
    setup.freeplay_params->rating.weights.burning_objects = 20.0f;
    for (const bool challenge : {false, true}) {
        setup.challenge = challenge;
        Simulation sim(setup);
        const ObjectId crate = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "crate_1", {0, 0, 0}, 0, kNoPlayer});
        sim.tick();
        CHECK(!sim.freeplay_over());
        sim.execute(cmd::Ignite{crate, {}, 0.0f});
        sim.tick();
        CHECK(sim.freeplay_over() == challenge);
    }
}

TEST_CASE("sim freeplay: cleanup removes bodies nobody's units are near") {
    SimSetup setup = make_freeplay_setup(5, 0.0f, 0.0f);
    setup.freeplay_params->cleanup.wait_min = 2.0f;
    setup.freeplay_params->cleanup.wait_max = 2.0f;
    setup.freeplay_params->cleanup.killed_person_radius = 20.0f; // metres
    Simulation sim(setup);
    const auto body = [&](float x) {
        const ObjectId id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "civilian", {x, 0, 0}, 0, kNoPlayer});
        sim.execute(cmd::InjurePerson{id, InjuryReason::Unknown});
        sim.execute(cmd::KillPerson{id});
        return id;
    };
    const ObjectId near = body(500.0f);
    const ObjectId far = body(9000.0f);
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "engine.e4p", "engine_1", {0, 0, 0}, 0, kHostPlayer});
    for (int i = 0; i < 4 * setup.tick_rate; ++i) {
        sim.tick();
    }
    CHECK(sim.world().exists(near));
    CHECK(!sim.world().exists(far));
}

TEST_CASE("sim freeplay: a huge safety radius keeps the dead forever") {
    SimSetup setup = make_freeplay_setup(5, 0.0f, 0.0f);
    setup.freeplay_params->cleanup.wait_min = 1.0f;
    setup.freeplay_params->cleanup.wait_max = 1.0f;
    setup.freeplay_params->cleanup.killed_person_radius = 2000000000.0f;
    Simulation sim(setup);
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "civilian", {0, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::KillPerson{id});
    for (int i = 0; i < 3 * setup.tick_rate; ++i) {
        sim.tick();
    }
    CHECK(sim.world().exists(id));
}
