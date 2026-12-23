#pragma once

#include "oe/sim/world.hpp"

namespace oe::sim {

// Placed casualties waiting for a later scene can be hidden individually
// or enclosed in a hidden wreck. Transport passengers remain in play.
inline bool in_hidden_wreck(const World& world, const Mover& person) {
    const Mover* vehicle = person.vehicle ? world.mover(person.vehicle) : nullptr;
    return vehicle && vehicle->enclosed_person == person.id && (world.flags(vehicle->slot) & kHidden);
}

} // namespace oe::sim
