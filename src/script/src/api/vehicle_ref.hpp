#pragma once
// What the OpenEmery vehicle namespaces (OEPhysics, OEDamage, OETrapped) share: turning a
// script's pointer into a vehicle that exists. What the numbers may be is checked by the
// simulation, which refuses the command (bridge::try_execute).
#include "api/bridge.hpp"

namespace oe::legacy_api {

// The vehicle of a script's pointer; nothing for NULL, a removed object or another kind.
inline sim::ObjectId vehicle_ref(const GameObject* object) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !object || !bridge::valid_ptr(object)) {
        return {};
    }
    const sim::ObjectId id = bridge::as_object(*object);
    if (!id || !s->world().exists(id) || s->world().kind(s->world().slot(id)) != sim::ObjectKind::Vehicle) {
        return {};
    }
    return id;
}

} // namespace oe::legacy_api
