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
    // The bridge reports the off-map position while kUnplaced keeps this out of queries.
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
    Vehicle vehicle = spawn_object<Vehicle>(sim::ObjectKind::Vehicle, prototype, name);
    // Station scripts read and toggle this switch immediately, before the next tick.
    // Keep map placements, helper objects and civilian spawns out of the response.
    if (const auto id = bridge::as_object(vehicle); id && bridge::simulation()->is_squad_unit(id)) {
        vehicle.EnableBlueLights(true);
    }
    return vehicle;
}

void Game::RemoveGameObject(GameObject* obj) {
    if (!bridge::valid_ptr(obj)) {
        return;
    }
    if (const sim::ObjectId id = bridge::as_object(*obj)) {
        bridge::execute(sim::cmd::Remove{id});
    }
}

void Vehicle::Destroy() {
    if (const sim::ObjectId id = bridge::as_object(*this);
        id && bridge::is_kind(*this, sim::ObjectKind::Vehicle)) {
        bridge::execute(sim::cmd::SetFireValue{id, {}, sim::FireValue::DestroyVehicle, 0.0f});
    }
}

} // namespace oe::legacy_api
