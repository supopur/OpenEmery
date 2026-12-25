#pragma once

#include "oe/sim/simulation.hpp"

namespace oe::sim {

// Legacy lines have no nozzle parameters. Estimate their throw at 1,200 units
// with default settings, keeping the existing hand_range tuning proportional.
// Pressure-driven lines use Simulation::nozzle_reach for their actual throw.
inline float hand_reach(const FireParams& params, const Hose* hose) {
    constexpr float hose_factor = 1200.0f / 450.0f;
    return params.hand_range * (hose && hose->size == HoseSize::None ? hose_factor : 1.0f);
}

} // namespace oe::sim
