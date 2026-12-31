#pragma once

#include "oe/sim/simulation.hpp"
#include "simulation_names.hpp"

#include <algorithm>

namespace oe::sim::detail {

inline bool open_pose(const std::string& clip) {
    return equal_ci(clip, "open") || equal_ci(clip, "opened");
}

// Some animated gates have a solid shape in the closed pose even when the script
// opens the terrain underneath. Only move a single thin panel out of the way.
// A house, a vehicle or a prop with a separate frame must keep its other parts.
inline bool gate_panel(const World& world, const SimSetup& setup, ObjectId id) {
    const auto slot = world.slot(id);
    if (slot == World::kNoSlot || world.kind(slot) != ObjectKind::Object) return false;
    const auto key = lower_ascii(world.prototype(slot));
    const auto shapes = setup.collision.find(key);
    const auto unit = setup.units.find(key);
    if (shapes == setup.collision.end() || shapes->second.size() != 1 || unit == setup.units.end()) {
        return false;
    }
    const auto& shape = shapes->second.front();
    if (shape.type != model::CollisionShape::Type::Box) return false;
    const auto box = obstacle_of(shape, world.position(slot), world.rotation(slot), id);
    const auto [thin, wide] = std::minmax(box.half_length, box.half_width);
    if (thin * 4 > wide || box.z_max - box.z_min < 60) return false;
    const auto& clips = unit->second.animations;
    return std::ranges::find(clips, "open") != clips.end() && std::ranges::find(clips, "close") != clips.end();
}

// Both a queued SwitchAnim and an immediate SetAnimation replace the persistent
// clip. Return true when the caller must refresh the panel's pathfinding obstacles.
[[nodiscard]] inline bool start_object_animation(World& world, const SimSetup& setup, ObjectId id,
                                                 const std::string& clip, double now) {
    auto& state = world.edit_anim_state(id);
    const bool changed = open_pose(state.animation) != open_pose(clip);
    state.animation = clip;
    state.started = now;
    state.time = 0;
    state.has_time = false;
    state.playing = true;
    return changed && gate_panel(world, setup, id);
}

} // namespace oe::sim::detail
