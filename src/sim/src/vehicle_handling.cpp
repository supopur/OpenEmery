// How one vehicle drives, as scripts set it, and what scripts read of its driving
// (docs/sim.md "Vehicle handling"). The driving itself is in vehicle_drive.cpp; it takes the set
// values from MoverParams, which the route searches on other threads copy with the mover.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {

constexpr float kBlockedSpeed = 30; // slower than this counts as stopped, units/s

} // namespace

const char* Simulation::set_vehicle_handling(const cmd::SetVehicleHandling& c) {
    const std::uint32_t slot = world_.slot(c.object);
    if (slot == World::kNoSlot) {
        return "no such object";
    }
    if (world_.kind(slot) != ObjectKind::Vehicle) {
        return "not a vehicle";
    }
    if (c.what > HandlingValue::All) {
        return "unknown handling value";
    }
    const bool driving = c.what <= HandlingValue::CornerGrip;
    if (c.what != HandlingValue::All && (!std::isfinite(c.value) || (driving && c.value < 0))) {
        return "bad handling value";
    }
    const MoverParams defaults = vehicle_params(world_.prototype(slot));
    Mover& m = world_.ensure_mover(c.object, defaults);
    // 0 takes the setting back; anything else is kept inside its range.
    const auto set = [&](float& stored, float& param, float fallback, float lowest, float highest) {
        stored = c.value > 0 ? std::clamp(c.value, lowest, highest) : 0.0f;
        param = stored > 0 ? stored : fallback;
    };
    switch (c.what) {
    case HandlingValue::Acceleration:
        set(m.handling.acceleration, m.params.acceleration, defaults.acceleration, 20, 3000);
        break;
    case HandlingValue::Braking:
        set(m.handling.braking, m.params.deceleration, defaults.deceleration, 50, 3000);
        break;
    case HandlingValue::TurningRadius:
        // Not below 120: the manoeuvre searches plan nothing tighter.
        set(m.handling.turning_radius, m.params.turn_radius, defaults.turn_radius, 120, 1500);
        break;
    case HandlingValue::CornerGrip:
        m.handling.corner_grip = c.value > 0 ? std::clamp(c.value, 50.0f, 3000.0f) : 0.0f;
        break;
    case HandlingValue::ResponseApproach:
        m.handling.response_approach = c.value < 0 ? -1.0f : std::min(c.value, 100000.0f);
        break;
    case HandlingValue::ResponseYield:
        m.handling.response_yield = static_cast<std::int8_t>(c.value < 0 ? -1 : c.value != 0 ? 1 : 0);
        break;
    case HandlingValue::All:
        // Only what was set is written back, so the rest stays as it is.
        if (m.handling.acceleration > 0) m.params.acceleration = defaults.acceleration;
        if (m.handling.braking > 0) m.params.deceleration = defaults.deceleration;
        if (m.handling.turning_radius > 0) m.params.turn_radius = defaults.turn_radius;
        m.handling = {};
        break;
    }
    return nullptr;
}

void Simulation::refresh_handling(ObjectId vehicle) {
    Mover* m = world_.mover(vehicle);
    // A vehicle whose driving no script touched keeps what it was made with, as before.
    if (!m || !m->handling.driving_set() || m->handling.acceleration > 0 ||
        world_.kind(m->slot) != ObjectKind::Vehicle) {
        return;
    }
    m->params.acceleration = vehicle_params(world_.prototype(m->slot)).acceleration;
}

float Simulation::handling_value(ObjectId vehicle, HandlingValue what) const {
    const std::uint32_t slot = world_.slot(vehicle);
    if (slot == World::kNoSlot || world_.kind(slot) != ObjectKind::Vehicle) {
        return 0;
    }
    const Mover* m = world_.mover(vehicle);
    const MoverParams params = m ? m->params : vehicle_params(world_.prototype(slot));
    const VehicleHandling handling = m ? m->handling : VehicleHandling{};
    switch (what) {
    case HandlingValue::Acceleration: return params.acceleration;
    case HandlingValue::Braking: return params.deceleration;
    case HandlingValue::TurningRadius: return params.turn_radius;
    case HandlingValue::CornerGrip:
        return handling.corner_grip > 0 ? handling.corner_grip : kDefaultCornerGrip;
    case HandlingValue::ResponseApproach: {
        if (handling.response_approach >= 0) return handling.response_approach;
        float distance = setup_.response.siren_off_distance;
        world_.data().get_float(DataOwner::of(vehicle), "oe.response.approach", distance);
        return distance;
    }
    case HandlingValue::ResponseYield: {
        if (handling.response_yield >= 0) return handling.response_yield;
        bool yield = true;
        world_.data().get_bool(DataOwner::of(vehicle), "oe.response.yield", yield);
        return yield ? 1.0f : 0.0f;
    }
    case HandlingValue::All: break;
    }
    return 0;
}

bool Simulation::vehicle_blocked(ObjectId vehicle) const {
    const Mover* m = world_.mover(vehicle);
    if (!m || world_.kind(m->slot) != ObjectKind::Vehicle || m->actions.empty() ||
        std::abs(m->speed) >= kBlockedSpeed) {
        return false;
    }
    return m->blocked_time > 0 || (m->blocker && m->queued);
}

ObjectId Simulation::vehicle_blocker(ObjectId vehicle) const {
    if (!vehicle_blocked(vehicle)) {
        return {};
    }
    const ObjectId blocker = world_.mover(vehicle)->blocker;
    return blocker && world_.exists(blocker) ? blocker : ObjectId{};
}

Vec3 Simulation::vehicle_destination(ObjectId vehicle) const {
    const Mover* m = world_.mover(vehicle);
    if (!m || world_.kind(m->slot) != ObjectKind::Vehicle || m->actions.empty()) {
        return {};
    }
    if (!m->route.empty()) {
        return m->route.back().position;
    }
    // Its route is still being searched.
    const Action& action = m->actions.front();
    return action.type == Action::Type::Move ? action.target : Vec3{};
}

} // namespace oe::sim
