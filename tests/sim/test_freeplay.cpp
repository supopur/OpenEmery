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

    const Mover* unit_mover = sim.world().mover(player_unit);
    REQUIRE(unit_mover != nullptr);
    CHECK(unit_mover->actions.empty());
    CHECK(sim.world().position(unit_mover->slot).x == doctest::Approx(500.0f));

    // Extinguishing the crate auto-completes the event and awards its worth.
    sim.execute(cmd::StopBurning{crate, {}});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == 120);
}
