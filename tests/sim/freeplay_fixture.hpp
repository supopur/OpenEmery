#pragma once

#include "oe/sim/simulation.hpp"

#include <cmath>

namespace oe::sim::test {

inline SimSetup make_freeplay_setup(std::uint32_t seed, float initial_wait = 0.0f, float freq_factor = 1.0f) {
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

inline void run_rescue(Simulation& sim, float seconds) {
    for (int i = 0; i < static_cast<int>(std::lround(seconds / sim.dt())); ++i) sim.tick();
}

} // namespace oe::sim::test
