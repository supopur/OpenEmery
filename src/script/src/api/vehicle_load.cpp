// Prototype/model swapping and vehicle passenger/transport/enclosed-person load
// (Stage S2). Every state change goes through a sim command.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cstdint>

namespace oe::legacy_api {
namespace {

sim::ObjectId vehicle_id(const Vehicle& v) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(v);
    if (!s || !id) {
        return sim::kNoObject;
    }
    const std::uint32_t slot = s->world().slot(id);
    return slot != sim::World::kNoSlot && s->world().kind(slot) == sim::ObjectKind::Vehicle ? id : sim::kNoObject;
}

} // namespace

// --- GameObject --------------------------------------------------------------

void GameObject::ChangePrototype(const char* name) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (id && name && *name) {
        bridge::execute(sim::cmd::ChangePrototype{id, name});
    }
}

// **likely**: stores a model path override on World::model(slot) without changing the
// prototype, leaving the renderer to pick it up from the world.
void GameObject::ChangeModel(const char* name) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (id && name && *name) {
        bridge::execute(sim::cmd::ChangeModel{id, name});
    }
}

// --- Vehicle -----------------------------------------------------------------

// **likely**: `force == false` keeps max_passengers at or above the current passenger
// count instead of evicting seated people; `force == true` sets the cap unconditionally.
void Vehicle::SetMaxPassengers(int max, bool force) {
    const sim::ObjectId id = vehicle_id(*this);
    if (id) {
        bridge::execute(sim::cmd::SetMaxPassengers{id, static_cast<std::uint32_t>(std::max(0, max)), force});
    }
}

// **likely**: same `force` rule as SetMaxPassengers.
void Vehicle::SetMaxTransports(int max, bool force) {
    const sim::ObjectId id = vehicle_id(*this);
    if (id) {
        bridge::execute(sim::cmd::SetMaxTransports{id, static_cast<std::uint32_t>(std::max(0, max)), force});
    }
}

bool Vehicle::RemovePassenger(Person& person) {
    const sim::ObjectId vehicle = vehicle_id(*this);
    const sim::ObjectId p = bridge::as_object(person);
    sim::Simulation* s = bridge::simulation();
    if (!s || !vehicle || !p) {
        return false;
    }
    const sim::Mover* v = s->world().mover(vehicle);
    if (!v || std::find(v->passengers.begin(), v->passengers.end(), p) == v->passengers.end()) {
        return false;
    }
    bridge::execute(sim::cmd::RemovePassenger{vehicle, p});
    const sim::Mover* pm = s->world().mover(p);
    return pm && !pm->vehicle;
}

bool Vehicle::AddTransport(Person& person) {
    const sim::ObjectId vehicle = vehicle_id(*this);
    const sim::ObjectId p = bridge::as_object(person);
    sim::Simulation* s = bridge::simulation();
    if (!s || !vehicle || !p) {
        return false;
    }
    bridge::execute(sim::cmd::AddTransport{vehicle, p});
    const sim::Mover* pm = s->world().mover(p);
    return pm && pm->vehicle == vehicle;
}

bool Vehicle::RemoveTransport(Person& person) {
    const sim::ObjectId vehicle = vehicle_id(*this);
    const sim::ObjectId p = bridge::as_object(person);
    sim::Simulation* s = bridge::simulation();
    if (!s || !vehicle || !p) {
        return false;
    }
    const sim::Mover* v = s->world().mover(vehicle);
    if (!v || std::find(v->transports.begin(), v->transports.end(), p) == v->transports.end()) {
        return false;
    }
    bridge::execute(sim::cmd::RemoveTransport{vehicle, p});
    const sim::Mover* pm = s->world().mover(p);
    return pm && !pm->vehicle;
}

bool Vehicle::HasTransportOnStretcher() const {
    const sim::ObjectId vehicle = vehicle_id(*this);
    sim::Simulation* s = bridge::simulation();
    if (!s || !vehicle) {
        return false;
    }
    const sim::Mover* v = s->world().mover(vehicle);
    return v && v->stretcher_patient && sim::is_service_helicopter(s->vehicle_type(vehicle));
}

bool Vehicle::HasEnclosedPerson() const {
    const sim::ObjectId vehicle = vehicle_id(*this);
    sim::Simulation* s = bridge::simulation();
    if (!s || !vehicle) {
        return false;
    }
    return (s->object_flags(vehicle) & static_cast<std::uint32_t>(OF_PERSON_ENCLOSED)) != 0;
}

bool Vehicle::SetEnclosedPerson(const char* name) {
    const sim::ObjectId vehicle = vehicle_id(*this);
    sim::Simulation* s = bridge::simulation();
    if (!s || !vehicle || !name || !*name) {
        return false;
    }
    const sim::ObjectId p = s->world().find_by_name(name);
    if (!p) {
        return false;
    }
    const std::uint32_t pslot = s->world().slot(p);
    if (pslot == sim::World::kNoSlot || s->world().kind(pslot) != sim::ObjectKind::Person) {
        return false;
    }
    bridge::execute(sim::cmd::SetEnclosedPerson{vehicle, p});
    return HasEnclosedPerson();
}

bool Vehicle::RemoveEnclosedPerson() {
    const sim::ObjectId vehicle = vehicle_id(*this);
    if (!vehicle || !HasEnclosedPerson()) {
        return false;
    }
    bridge::execute(sim::cmd::RemoveEnclosedPerson{vehicle});
    return !HasEnclosedPerson();
}

// --- Game --------------------------------------------------------------------

bool Game::ExistsCarWithEnclosedPerson() {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        if (s->world().kind(slot) == sim::ObjectKind::Vehicle && !(s->world().flags(slot) & sim::kHidden) &&
            (s->object_flags(s->world().id(slot)) & static_cast<std::uint32_t>(OF_PERSON_ENCLOSED)) != 0) {
            return true;
        }
    }
    return false;
}

} // namespace oe::legacy_api
