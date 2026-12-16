// Rigid body physics: GameObject::*Physics*, collision settings and queries (docs/sim.md,
// "Physics"). Every change is a sim command (cmd::SetPhysics, ApplyForce, ExplosionForce);
// queries read sim::PhysicsSystem. Nothing is kept here.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <cmath>

namespace oe::legacy_api {
namespace {

const sim::PhysicsSettings* settings_of(const Actor& a) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    return s && id ? s->physics().find(id) : nullptr;
}

// Runs the change; true if the object has physics afterwards.
bool change(const Actor& a, sim::PhysicsValue what, float value, oe::Vec3 vec = {}) {
    const sim::ObjectId id = bridge::as_object(a);
    if (!id || !std::isfinite(value)) {
        return false;
    }
    bridge::execute(sim::cmd::SetPhysics{id, what, value, vec});
    const auto* s = settings_of(a);
    return s && s->enabled;
}

} // namespace

void GameObject::EnablePhysics() {
    change(*this, sim::PhysicsValue::Enabled, 1);
}
void GameObject::DisablePhysics() {
    change(*this, sim::PhysicsValue::Enabled, 0);
}
// The bools are not understood yet (**likely**: whether to keep the speed, ...); ignored.
bool GameObject::EnablePhysicsSimulation(bool, bool, bool) {
    return change(*this, sim::PhysicsValue::Simulating, 1);
}
bool GameObject::DisablePhysicsSimulation(bool) {
    const bool had = settings_of(*this) && settings_of(*this)->enabled;
    change(*this, sim::PhysicsValue::Simulating, 0);
    return had;
}
bool GameObject::IsPhysicsSimulationEnabled() {
    const auto* s = settings_of(*this);
    return s && s->enabled && s->simulating;
}
bool GameObject::FreezePhysics() const {
    return change(*this, sim::PhysicsValue::Frozen, 1);
}
bool GameObject::UnfreezePhysics() const {
    return change(*this, sim::PhysicsValue::Frozen, 0);
}
bool GameObject::IsPhysicsFreezed() const {
    const auto* s = settings_of(*this);
    return s && s->enabled && s->frozen;
}

// **likely**: the int is a mode, 0 a force over the step, anything else an impulse.
void GameObject::ApplyForce(int mode, const Vector& force, const Vector& point) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::ApplyForce{id, bridge::vec_from_legacy(force), bridge::vec_from_legacy(point),
                                             mode != 0});
    }
}
// **likely**: the name picks a preset; every name gets a 15 m burst that gives 15 m/s at the centre.
void GameObject::AddExplosionForceField(const char*) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::ExplosionForce{id, 1500.0f, 1500.0f});
    }
}

void GameObject::SetPhysicsVelocity(float x, float y, float z) {
    change(*this, sim::PhysicsValue::Velocity, 0, {x, y, z});
}
// **likely**: the int is the body index; only body 0 exists.
bool GameObject::GetPhysicsLinearVelocity(int body, Vector& out) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    oe::Vec3 v;
    if (body != 0 || !s || !id || !s->physics().linear_velocity(id, v)) {
        return false;
    }
    out = bridge::vec_to_legacy(v);
    return true;
}
bool GameObject::SetPhysicsPosition(const Vector& p) {
    return change(*this, sim::PhysicsValue::Position, 0, bridge::vec_from_legacy(p));
}
bool GameObject::GetPhysicsPosition(Vector& out) const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    oe::Vec3 v;
    if (!s || !id || !s->physics().body_position(id, v)) {
        return false;
    }
    out = bridge::vec_to_legacy(v);
    return true;
}
float GameObject::GetPhysicsMass() {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    return s && id ? s->physics().mass(id) : 0.0f;
}
void GameObject::SetPhysicsFriction(float f) {
    change(*this, sim::PhysicsValue::Friction, f);
}
void GameObject::SetPhysicsStatic(bool on) {
    change(*this, sim::PhysicsValue::Static, on ? 1.0f : 0.0f);
}
// **likely**: floating means a simulated body standing over water.
bool GameObject::IsPhysicsObjectFloating() {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    oe::Vec3 p;
    if (!s || !id || !IsPhysicsSimulationEnabled() || !s->physics().body_position(id, p)) {
        return false;
    }
    const auto cell = s->grid().cell_at(p.x, p.y);
    return cell && s->grid().water_cell(*cell);
}
bool GameObject::HasPhysicsCollision() {
    const auto* s = settings_of(*this);
    return s && s->enabled && s->touched;
}
// **likely**: the int is seconds; then the script's OnPhysicsEvent is due (event::PhysicsEvent).
bool GameObject::StartPhysicsEvent(int seconds) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (!id) {
        return false;
    }
    bridge::execute(sim::cmd::SetPhysics{id, sim::PhysicsValue::StartEvent, static_cast<float>(seconds), {}});
    return true;
}
void GameObject::SetCollisionMode(PhysicCollisionMode mode) {
    change(*this, sim::PhysicsValue::CollisionMode, static_cast<float>(mode));
}
void GameObject::DisableCollisionResponse() {
    change(*this, sim::PhysicsValue::NoResponse, 1);
}
// Only stored for now: the threshold is not used by the step yet.
bool GameObject::SetCollisionResponseByForces(float threshold) {
    return change(*this, sim::PhysicsValue::ResponseByForces, threshold);
}
bool GameObject::ActivateOBBCollision() {
    return change(*this, sim::PhysicsValue::Obb, 1);
}
// **likely**: whether the last step touched something with the OBB option on.
bool GameObject::GetOBBCollision() {
    const auto* s = settings_of(*this);
    return s && s->enabled && s->obb_touched;
}
bool GameObject::CheckCollision(const Vector& at) const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    return s && id && s->physics().would_collide(s->world(), id, bridge::vec_from_legacy(at));
}
void GameObject::EnableOnContactCallback(bool on) {
    change(*this, sim::PhysicsValue::ContactCallback, on ? 1.0f : 0.0f);
}

} // namespace oe::legacy_api
