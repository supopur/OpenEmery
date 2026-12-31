#pragma once

#include "oe/sim/water_air.hpp"

namespace oe::sim {

// Pick a water click for a carrier's ramp marker. The returned point
// still goes through the selected unit's script target checks.
std::optional<Vec3> launch_target(const Simulation& sim, const LandingStage& stage);

} // namespace oe::sim
