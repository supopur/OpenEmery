#pragma once

#include "oe/sim/vec.hpp"
#include "oe/sim/world.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

// Reach is measured from the person's position to the object surface.
// Use the placement bounds, or the same default radius as approach_point
// for spawned props without dimensions.
inline bool within_pull_reach(const World& world, ObjectId object, Vec3 from) {
    const auto slot = world.slot(object);
    if (slot == World::kNoSlot) return false;
    const auto centre = world.position(slot);
    const auto radius = world.radius_xy(slot);
    const float gap = std::max(0.f, distance_xy(from, centre) - (radius > 0 ? radius : 50.f));
    return std::hypot(gap, from.z - centre.z) <= 100;
}

} // namespace oe::sim
