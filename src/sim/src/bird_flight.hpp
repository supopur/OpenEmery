#pragma once

#include "oe/sim/simulation.hpp"

#include <algorithm>

namespace oe::sim::detail {

// Animal behaviours from the script API. Pigeons (11) stand on the ground.
inline bool flying_bird(const PersonState* p) {
    return p && p->role == PersonRole::Animal &&
           (p->behaviour == 7 || p->behaviour == 8 || p->behaviour == 9); // crow, dove, seagull
}

inline Vec3 flight_point(const Simulation& sim, Vec3 point) {
    // Inferred from the base missions' bird placements. Higher paths supply
    // absolute altitudes, so adding this distance to every path would lift them twice.
    constexpr float clearance = 800;
    point.z = std::max(point.z, sim.terrain_height(point.x, point.y) + clearance);
    return point;
}

} // namespace oe::sim::detail
