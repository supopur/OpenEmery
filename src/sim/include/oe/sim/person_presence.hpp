#pragma once

#include "oe/sim/world.hpp"

namespace oe::sim {

// Placed casualties waiting for a later scene can be hidden individually
// or enclosed in a hidden wreck. Transport passengers remain in play.
inline bool in_hidden_wreck(const World& world, const Mover& person) {
    const Mover* vehicle = person.vehicle ? world.mover(person.vehicle) : nullptr;
    return vehicle && vehicle->enclosed_person == person.id && (world.flags(vehicle->slot) & kHidden);
}

// Inside a visible building the roof can hide the patient. A hidden
// building (for instance a plane staged for a later crash) hides the scene.
inline bool in_visible_house(const World& world, const Mover& person) {
    const auto house = world.slot(person.house);
    return house != World::kNoSlot && !(world.flags(house) & kHidden);
}

// Keep the free play rating and casualty updates in step while a scene waits.
inline bool waiting_for_scene(const World& world, ObjectId id) {
    const auto slot = world.slot(id);
    if (slot == World::kNoSlot) return true;
    const auto flags = world.flags(slot);
    if (!(flags & kHidden)) return false;
    if (!(flags & (kInVehicle | kInHouse))) return true;
    const Mover* person = world.mover(id);
    if (flags & kInHouse) return !person || !in_visible_house(world, *person);
    return person && in_hidden_wreck(world, *person);
}

} // namespace oe::sim
