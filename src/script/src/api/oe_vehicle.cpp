// OpenEmery OEVehicle namespace (api/openemery/vehicle.json): how one vehicle drives, and what it
// is doing on the road (docs/modding/openemery-api.md). A NULL, removed or non-vehicle object, or
// a command the simulation refuses, gives false, zero or NULL.
#include "api/markers.hpp"
#include "api/vehicle_ref.hpp"
#include "host_hooks.hpp"

#include "legacy_api.hpp"

#include <cmath>

namespace oe::legacy_api::OEVehicle {
namespace {

bool set(GameObject* v, sim::HandlingValue what, float value) {
    const sim::ObjectId id = vehicle_ref(v);
    return id && bridge::try_execute(sim::cmd::SetVehicleHandling{id, what, value});
}

float get(GameObject* v, sim::HandlingValue what) {
    const sim::ObjectId id = vehicle_ref(v);
    return id ? bridge::simulation()->handling_value(id, what) : 0.0f;
}

const sim::Mover* mover_of(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    return id ? bridge::simulation()->world().mover(id) : nullptr;
}

} // namespace

bool SetAcceleration(GameObject* v, float value) {
    return set(v, sim::HandlingValue::Acceleration, value);
}

float GetAcceleration(GameObject* v) {
    return get(v, sim::HandlingValue::Acceleration);
}

bool SetBraking(GameObject* v, float value) {
    return set(v, sim::HandlingValue::Braking, value);
}

float GetBraking(GameObject* v) {
    return get(v, sim::HandlingValue::Braking);
}

bool SetTurningRadius(GameObject* v, float radius) {
    return set(v, sim::HandlingValue::TurningRadius, radius);
}

float GetTurningRadius(GameObject* v) {
    return get(v, sim::HandlingValue::TurningRadius);
}

bool SetCornerGrip(GameObject* v, float value) {
    return set(v, sim::HandlingValue::CornerGrip, value);
}

float GetCornerGrip(GameObject* v) {
    return get(v, sim::HandlingValue::CornerGrip);
}

bool SetResponseApproach(GameObject* v, float distance) {
    return set(v, sim::HandlingValue::ResponseApproach, distance);
}

float GetResponseApproach(GameObject* v) {
    return get(v, sim::HandlingValue::ResponseApproach);
}

bool SetResponseYield(GameObject* v, bool on) {
    return set(v, sim::HandlingValue::ResponseYield, on ? 1.0f : 0.0f);
}

bool GetResponseYield(GameObject* v) {
    return get(v, sim::HandlingValue::ResponseYield) != 0.0f;
}

bool ResetHandling(GameObject* v) {
    return set(v, sim::HandlingValue::All, 0.0f);
}

float GetSpeed(GameObject* v) {
    const sim::Mover* m = mover_of(v);
    return m ? std::abs(m->speed) : 0.0f;
}

int GetResponse(GameObject* v) {
    const sim::Mover* m = mover_of(v);
    return m ? static_cast<int>(m->response) : 0;
}

bool IsBlocked(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    return id && bridge::simulation()->vehicle_blocked(id);
}

GameObject* GetBlocker(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    const sim::ObjectId blocker = id ? bridge::simulation()->vehicle_blocker(id) : sim::ObjectId{};
    return blocker ? bridge::borrow_game_object(blocker) : nullptr;
}

Vector GetDestination(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    return id ? bridge::vec_to_legacy(bridge::simulation()->vehicle_destination(id))
              : Vector(0.0f, 0.0f, 0.0f);
}

bool Hitch(GameObject* leader, const char* leader_marker, GameObject* follower, const char* follower_marker,
           float min_angle, float max_angle) {
    const sim::ObjectId lead = vehicle_ref(leader);
    const sim::ObjectId follow = vehicle_ref(follower);
    if (!lead || !follow) return false;
    const auto* a = find_marker(leader, leader_marker);
    const auto* b = find_marker(follower, follower_marker);
    if (!a || !b) {
        const char* missing = !a ? leader_marker : follower_marker;
        script::detail::script_output(script::ScriptMessage::Severity::Warning,
                                      std::string("OEVehicle::Hitch: no position marker \"") +
                                          (missing ? missing : "") + "\"");
        return false;
    }
    return bridge::try_execute(
        sim::cmd::HitchVehicle{lead, follow, a->position, b->position, min_angle, max_angle, true});
}

bool Unhitch(GameObject* follower) {
    const sim::ObjectId id = vehicle_ref(follower);
    return id && bridge::try_execute(sim::cmd::HitchVehicle{{}, id, {}, {}, 0, 0, false});
}

bool SetAxle(GameObject* follower, const char* marker) {
    const sim::ObjectId id = vehicle_ref(follower);
    const auto* m = id ? find_marker(follower, marker) : nullptr;
    return m && bridge::try_execute(sim::cmd::SetHitchAxle{id, m->position.x});
}

GameObject* GetTrailer(GameObject* leader) {
    const sim::ObjectId id = vehicle_ref(leader);
    const sim::ObjectId behind = id ? bridge::simulation()->hitched_behind(id) : sim::ObjectId{};
    return behind ? bridge::borrow_game_object(behind) : nullptr;
}

} // namespace oe::legacy_api::OEVehicle
