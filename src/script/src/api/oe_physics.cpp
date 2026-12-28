// OpenEmery OEPhysics namespace (api/openemery/physics.json): vehicles that a script launches
// and lets collide (docs/modding/openemery-api.md). The simulation does all of it; these only
// ask it and send commands. A NULL, removed or non-vehicle object, or a command the simulation
// refuses, gives false or zero.
#include "api/vehicle_ref.hpp"

#include "legacy_api.hpp"

#include <cmath>

namespace oe::legacy_api::OEPhysics {
namespace {

bool has_body(sim::ObjectId id) {
    return id && bridge::simulation()->has_vehicle_body(id);
}

} // namespace

bool SetBody(GameObject* v, float length, float width, float height, float mass, float centre_height,
             float crumple_ends, float crumple_sides) {
    const sim::ObjectId id = vehicle_ref(v);
    return id && bridge::try_execute(
                     sim::cmd::SetVehicleBody{id, length, width, height, mass, centre_height,
                                              crumple_ends, crumple_sides});
}

bool Launch(GameObject* v, float speed) {
    const sim::ObjectId id = vehicle_ref(v);
    return id && bridge::try_execute(sim::cmd::LaunchVehicle{id, speed});
}

bool SetGrip(GameObject* v, float along, float across) {
    const sim::ObjectId id = vehicle_ref(v);
    return id && bridge::try_execute(sim::cmd::SetVehicleGrip{id, along, across});
}

bool Release(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    return has_body(id) && bridge::try_execute(sim::cmd::ReleaseVehicleBody{id});
}

bool HasBody(GameObject* v) {
    return has_body(vehicle_ref(v));
}

bool IsMoving(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    return id && bridge::simulation()->vehicle_body_moving(id);
}

Vector GetSize(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    return id ? bridge::vec_to_legacy(bridge::simulation()->vehicle_size(id)) : Vector(0.0f, 0.0f, 0.0f);
}

bool ApplyImpulse(GameObject* v, const Vector& impulse, const Vector& point) {
    const sim::ObjectId id = vehicle_ref(v);
    // Only a rigid body can be pushed: not one that stands registered or is still being driven.
    oe::Vec3 velocity;
    return has_body(id) && bridge::simulation()->vehicle_body_moving(id) &&
           bridge::simulation()->physics().linear_velocity(id, velocity) &&
           bridge::try_execute(sim::cmd::ApplyForce{id, bridge::vec_from_legacy(impulse),
                                                    bridge::vec_from_legacy(point), true});
}

Vector GetVelocity(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    if (!id) {
        return Vector(0.0f, 0.0f, 0.0f);
    }
    const sim::Simulation& s = *bridge::simulation();
    oe::Vec3 velocity;
    if (!s.physics().linear_velocity(id, velocity)) {
        // A launched vehicle has no rigid body yet: it drives ahead at its speed.
        const sim::Mover* mover = s.world().mover(id);
        const float speed = mover && s.vehicle_body_moving(id) ? mover->speed : 0.0f;
        velocity = speed != 0.0f
                       ? oe::Vec3{std::cos(mover->heading) * speed, std::sin(mover->heading) * speed, 0.0f}
                       : oe::Vec3{};
    }
    return bridge::vec_to_legacy(velocity);
}

Vector GetSpin(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    oe::Vec3 spin;
    if (!id || !bridge::simulation()->physics().angular_velocity(id, spin)) {
        return Vector(0.0f, 0.0f, 0.0f);
    }
    return bridge::vec_to_legacy(spin);
}

float GetGripAlong(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    return id ? bridge::simulation()->vehicle_grip(id).first : 0.0f;
}

float GetGripAcross(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    return id ? bridge::simulation()->vehicle_grip(id).second : 0.0f;
}

} // namespace oe::legacy_api::OEPhysics
