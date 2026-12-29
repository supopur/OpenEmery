#pragma once

#include "oe/sim/simulation.hpp"
#include "oe/model/vehicle_type.hpp"

namespace oe::sim::detail {

inline std::optional<Vec3> departure_point(const SimSetup& setup, MoverClass cls) {
    if (cls == MoverClass::Boat || cls == MoverClass::Ship) return setup.water_base;
    if (cls == MoverClass::Airplane && setup.air_base) return setup.air_base;
    return setup.base;
}

// Use the mounted model's timeline, with stock estimates for name-only prototypes.
// Use the service fleet's timings when a prototype declares a matching clip.
inline float rotor_wait(const model::UnitPrototype* unit, std::int32_t role, bool starting,
                 const model::RotorAnimations& clips) {
    if (unit) {
        const float seconds = starting ? unit->rotor_start_seconds : unit->rotor_stop_seconds;
        if (seconds > 0 && std::isfinite(seconds)) return seconds;
    }
    if (!unit || std::ranges::find(unit->animations, starting ? clips.start : clips.stop) == unit->animations.end())
        return 0.5f;
    if (starting) return 3;
    namespace vt = model::vehicle_type;
    switch (role) {
    case vt::kAmbulanceRhc:
    case vt::kPoliceHeli: return 5.101f;
    case vt::kThwRescueHeli: return 7.501f;
    case vt::kTvHeli: return 2.934f;
    default: return 0.5f;
    }
}

} // namespace oe::sim::detail
