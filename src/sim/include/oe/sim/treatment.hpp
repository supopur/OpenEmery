#pragma once

#include <cstdint>

namespace oe::sim {

// Action::phase and the replicated PoseState::phase during Heal. The case changes
// hands at the bottom of the bend, between putobj and putobj_b in both directions.
enum class TreatmentPhase : std::uint8_t {
    Approach, Lower, Release, Kneel, Treat, Stand, Reach, Lift, Ready, StandingTreatment, ScriptedCase
};

constexpr bool case_on_ground(TreatmentPhase phase) {
    return phase >= TreatmentPhase::Release && phase <= TreatmentPhase::Reach;
}

} // namespace oe::sim
