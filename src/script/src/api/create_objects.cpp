// Object creation, removal and vehicle destruction (Stage S2).
// State changes go through sim::cmd::Spawn, sim::cmd::Remove and sim::cmd::SetFireValue.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <string>

namespace oe::legacy_api {
namespace {

template <class Handle>
Handle spawn_object(sim::ObjectKind kind, const char* prototype, const char* name) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !prototype || prototype[0] == '\0') {
        return {};
    }
    // **likely**: Game::Create* spawns at the origin with default heading and no owner;
    // scripts position and configure the returned handle afterwards.
    const sim::ObjectId id = s->world().next_id();
    bridge::execute(sim::cmd::Spawn{
        kind,
        std::string(prototype),
        name ? std::string(name) : std::string{},
        {},
        0.0f,
        sim::kNoPlayer,
        true, // not shown until the script places it
    });
    if (!s->world().exists(id)) {
        return {};
    }
    Handle out;
    out.oe_kind_ = bridge::kObject;
    out.oe_id_ = id.value;
    return out;
}

} // namespace

GameObject Game::CreateObject(const char* prototype, const char* name) {
    return spawn_object<GameObject>(sim::ObjectKind::Object, prototype, name);
}

Person Game::CreatePerson(const char* prototype, const char* name) {
    return spawn_object<Person>(sim::ObjectKind::Person, prototype, name);
}

Vehicle Game::CreateVehicle(const char* prototype, const char* name) {
    return spawn_object<Vehicle>(sim::ObjectKind::Vehicle, prototype, name);
}

void Game::RemoveGameObject(GameObject* obj) {
    if (!bridge::valid_ptr(obj)) {
        return;
    }
    if (const sim::ObjectId id = bridge::as_object(*obj)) {
        bridge::execute(sim::cmd::Remove{id});
    }
}

// **likely**: Vehicle::Destroy marks the vehicle destroyed (energy = 0, emitting
// event::Destroyed) without removing it from the world; scripts like mission 13 call
// Hide() followed by Destroy().
void Vehicle::Destroy() {
    if (const sim::ObjectId id = bridge::as_object(*this);
        id && bridge::is_kind(*this, sim::ObjectKind::Vehicle)) {
        bridge::execute(sim::cmd::SetFireValue{id, {}, sim::FireValue::Energy, 0.0f});
    }
}

} // namespace oe::legacy_api
