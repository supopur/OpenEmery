// Script camera (legacy Camera::). A script asks for a shot; the simulation keeps it and
// every view carries it out (docs/sim.md "Script camera and sound").
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::legacy_api {
namespace {

// The player a script named with OECamera::SetTargetPlayer, else none: the simulation then
// takes the player the script answers (docs/sim.md "Script camera and sound").
sim::PlayerId named_player() {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->camera_target() : sim::kNoPlayer;
}

bool finite(const Vector& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

void move(oe::Vec3 eye, oe::Vec3 forward, float seconds, bool report) {
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::CameraMove{eye, forward, std::isfinite(seconds) ? seconds : 0.0f, false, report, named_player()});
    }
}

oe::Vec3 eye_now() {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->camera_eye() : oe::Vec3{};
}

oe::Vec3 towards(oe::Vec3 eye, oe::Vec3 target) {
    const oe::Vec3 d{target.x - eye.x, target.y - eye.y, target.z - eye.z};
    const float length = std::hypot(d.x, d.y, d.z);
    return length > 1e-3f ? oe::Vec3{d.x / length, d.y / length, d.z / length} : oe::Vec3{};
}

// A turn at the same place, at once.
void turn(float yaw, float pitch) {
    if (std::isfinite(yaw) && std::isfinite(pitch)) {
        move(eye_now(), model::camera_forward(yaw, pitch), 0.0f, false);
    }
}

void lock(std::uint8_t bits, bool locked) {
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::CameraLock{bits, locked, named_player()});
    }
}

// An unknown name still ends as a move, so that a mission waiting for it goes on.
void to_named(const char* name, float seconds, bool report) {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return;
    }
    const model::MapCameraView* c = name ? s->map_camera(name) : nullptr;
    if (c) {
        move(c->position, model::camera_forward(c->yaw, c->pitch), seconds, report);
    } else {
        move(eye_now(), {}, seconds, report);
    }
}

void follow(const GameObject* object, const GameObject* look, oe::Vec3 offset) {
    if (bridge::simulation()) {
        const sim::ObjectId a = object ? bridge::as_object(*object) : sim::kNoObject;
        const sim::ObjectId b = look ? bridge::as_object(*look) : sim::kNoObject;
        bridge::execute(sim::cmd::CameraFollow{a, b, offset, named_player()});
    }
}

float pitch_limit(bool upper) {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return upper ? 89.0f : 0.0f;
    }
    const float degrees = upper ? s->script_camera().max_pitch : s->script_camera().min_pitch;
    // What the getters answer without a limit is **unknown**: the whole range.
    return degrees >= 0 ? degrees : upper ? 89.0f : 0.0f;
}

void set_pitch_limit(bool upper, float degrees) {
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::SetCameraPitchLimit{upper, degrees, named_player()});
    }
}

} // namespace

void Camera::StartTransition(const char* name, float seconds, bool, bool) { to_named(name, seconds, true); }

void Camera::StartTransition(const Vector& position, float yaw, float pitch, float, float seconds, bool, bool) {
    if (finite(position) && std::isfinite(yaw) && std::isfinite(pitch)) {
        move(bridge::vec_from_legacy(position), model::camera_forward(yaw, pitch), seconds, true);
    }
}

// Moves to look at a point from a height (Montana's "go to the callout": the point, the
// camera's height, yaw, pitch, roll, seconds). **Likely**, from that one use.
void Camera::StartTransition(const Vector& target, float height, float yaw, float pitch, float, float seconds,
                             bool, bool) {
    if (!finite(target) || !std::isfinite(height) || !std::isfinite(yaw) || !std::isfinite(pitch)) {
        return;
    }
    const oe::Vec3 at = bridge::vec_from_legacy(target);
    const oe::Vec3 f = model::camera_forward(yaw, pitch);
    const float back = f.z < -0.05f ? std::max((height - at.z) / -f.z, 300.0f) : 2000.0f;
    move({at.x - f.x * back, at.y - f.y * back, at.z - f.z * back}, f, seconds, true);
}

void Camera::Move(const char* name, const float seconds) { to_named(name, seconds, true); }

void Camera::SetCameraToLocation(const char* name) { to_named(name, 0.0f, false); }

void Camera::GetTransition(const char* name, Vector& position, float& yaw, float& pitch, float& roll) {
    const sim::Simulation* s = bridge::simulation();
    const model::MapCameraView* c = s && name ? s->map_camera(name) : nullptr;
    if (c) {
        position = bridge::vec_to_legacy(c->position);
        yaw = c->yaw;
        pitch = c->pitch;
        roll = c->roll;
    } else {
        position = bridge::vec_to_legacy(eye_now());
        GetRotation(yaw, pitch, roll);
    }
}

void Camera::GetRotation(float& yaw, float& pitch, float& roll) {
    const sim::Simulation* s = bridge::simulation();
    model::camera_angles(s ? s->camera_forward() : oe::Vec3{}, yaw, pitch);
    roll = 0;
}

void Camera::SetRotation(float yaw, float pitch, float) { turn(yaw, pitch); }
void Camera::SetCameraRotationTo(const float yaw, const float pitch, const float) { turn(yaw, pitch); }

void Camera::LookAt(const Vector& eye, const Vector& target) {
    if (finite(eye) && finite(target)) {
        const oe::Vec3 from = bridge::vec_from_legacy(eye);
        move(from, towards(from, bridge::vec_from_legacy(target)), 0.0f, false);
    }
}

// The second argument's meaning is **unknown**; the last is **likely** the time it takes.
void Camera::LookAtPoint(const Vector& point, bool, float, float seconds) {
    if (bridge::simulation() && finite(point)) {
        const oe::Vec3 eye = eye_now();
        move(eye, towards(eye, bridge::vec_from_legacy(point)), seconds, false);
    }
}

// The arguments after the target are **unknown** (the base game passes true, 50, 10).
void Camera::LookAtTarget(const GameObject* target, bool, float, float) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !target) {
        return;
    }
    // Looking at what is followed is one thing; else it replaces the follow.
    const sim::ObjectId id = bridge::as_object(*target);
    const bool same = id && s->script_camera().follow == id.value;
    bridge::execute(sim::cmd::CameraFollow{same ? id : sim::kNoObject, id, {}, named_player()});
}

// The third argument's meaning is **unknown** (the base game passes true with a zero
// offset).
void Camera::FollowTarget(const GameObject* target, const Vector& offset, bool) {
    follow(target, nullptr, finite(offset) ? bridge::vec_from_legacy(offset) : oe::Vec3{});
}

// Rotate(-10000, 0, 0, -10) turns until something else moves the camera: **likely** the
// first argument is the angle in degrees and the last the speed in degrees per second.
// Pitch and roll are not applied.
void Camera::Rotate(float yaw, float, float, float speed) {
    if (!bridge::simulation() || !std::isfinite(yaw) || !std::isfinite(speed)) {
        return;
    }
    constexpr float kPerDegree = std::numbers::pi_v<float> / 180.0f;
    if (speed == 0) {
        float now_yaw = 0, pitch = 0, roll = 0;
        GetRotation(now_yaw, pitch, roll);
        turn(now_yaw + yaw, pitch);
        return;
    }
    const float rate = std::copysign(std::fabs(speed) * kPerDegree, yaw);
    bridge::execute(sim::cmd::CameraSpin{rate, std::fabs(yaw) * kPerDegree, named_player()});
}

bool Camera::IsCameraTransitioning() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->camera_moving();
}

bool Camera::IsMoving() { return IsCameraTransitioning(); }

bool Camera::IsRotating() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const model::ScriptCamera& c = s->script_camera();
    return c.spin_rate != 0 && s->time() < c.spin_started + static_cast<double>(c.spin_angle / std::fabs(c.spin_rate));
}

void Camera::LockCameraMovement() { lock(model::kCameraLockMove, true); }
void Camera::UnlockCameraMovement() { lock(model::kCameraLockMove, false); }
void Camera::LockCameraRotation() { lock(model::kCameraLockRotate, true); }
void Camera::UnlockCameraRotation() { lock(model::kCameraLockRotate, false); }
void Camera::LockCameraZoom() { lock(model::kCameraLockZoom, true); }
void Camera::UnlockCameraZoom() { lock(model::kCameraLockZoom, false); }
void Camera::DisableCameraXYMovement() { lock(model::kCameraLockMove, true); }
void Camera::EnableCameraXYMovement() { lock(model::kCameraLockMove, false); }
void Camera::DisableCameraZMovement() { lock(model::kCameraLockZoom, true); }
void Camera::EnableCameraZMovement() { lock(model::kCameraLockZoom, false); }
void Camera::DisableCameraRotation() { lock(model::kCameraLockRotate, true); }
void Camera::EnableCameraRotation() { lock(model::kCameraLockRotate, false); }

void Camera::SetMinCamPitch(float degrees) { set_pitch_limit(false, degrees); }
float Camera::GetMinCamPitch() { return pitch_limit(false); }
void Camera::SetMaxCamPitch(float degrees) { set_pitch_limit(true, degrees); }
float Camera::GetMaxCamPitch() { return pitch_limit(true); }

void Camera::SetShakingEnabled(bool enabled) {
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::CameraShakeEnabled{enabled, named_player()});
    }
}

void Camera::StartCamShake(float seconds, float strength, bool) {
    if (bridge::simulation() && std::isfinite(strength) && std::isfinite(seconds)) {
        bridge::execute(sim::cmd::CameraShake{strength, seconds, named_player()});
    }
}

// OpenEmery: in multiplayer a camera call acts on one player (D-111). By default that is
// the player the script answers, else the host. A script can name another until it clears it.
namespace OECamera {

void SetTargetPlayer(int player) {
    if (bridge::refused_in_hook("OECamera::SetTargetPlayer")) return;
    if (sim::Simulation* s = bridge::simulation(); s && player > 0 && player <= static_cast<int>(sim::kMaxPlayerId)) {
        s->set_camera_target(sim::PlayerId{static_cast<std::uint32_t>(player)});
    }
}

int GetTargetPlayer() {
    const sim::Simulation* s = bridge::simulation();
    return s ? static_cast<int>(s->camera_player().value) : 0;
}

void ClearTargetPlayer() {
    if (bridge::refused_in_hook("OECamera::ClearTargetPlayer")) return;
    if (sim::Simulation* s = bridge::simulation()) {
        s->set_camera_target(sim::kNoPlayer);
    }
}

} // namespace OECamera

} // namespace oe::legacy_api

namespace oe::legacy_api {

// On the player's screen: **likely**. Judged from the camera the player last reported, with
// a generous cone, since the window's shape is not known here.
bool GameObject::IsInSight() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const sim::ObjectId id = bridge::as_object(*this);
    const std::uint32_t slot = id ? s->world().slot(id) : sim::World::kNoSlot;
    if (slot == sim::World::kNoSlot || (s->world().flags(slot) & sim::kHidden)) {
        return false;
    }
    const oe::Vec3 eye = s->camera_eye(), f = s->camera_forward(), p = s->world().position(slot);
    const oe::Vec3 d{p.x - eye.x, p.y - eye.y, p.z - eye.z};
    const float length = std::hypot(d.x, d.y, d.z);
    return length < 1.0f || (d.x * f.x + d.y * f.y + d.z * f.z) / length > 0.6f;
}

} // namespace oe::legacy_api
