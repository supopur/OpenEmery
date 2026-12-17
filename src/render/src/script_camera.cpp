#include "oe/render/script_camera.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::render {
namespace {

constexpr float kSteepest = 1.55f;    // short of straight up and down
constexpr float kShakeUnits = 10.0f;  // world units per unit of a shake's strength
constexpr float kMostShake = 100.0f;  // world units

Vec3 normalized(Vec3 v, Vec3 otherwise) {
    const float length = std::hypot(v.x, v.y, v.z);
    return length > 1e-3f ? Vec3{v.x / length, v.y / length, v.z / length} : otherwise;
}

float yaw_of(Vec3 forward) { return std::atan2(forward.x, forward.y); }
float pitch_of(Vec3 forward) { return std::asin(std::clamp(-forward.z, -1.0f, 1.0f)); }

Vec3 direction(float yaw, float pitch) {
    const float cp = std::cos(pitch);
    return {std::sin(yaw) * cp, std::cos(yaw) * cp, -std::sin(pitch)};
}

} // namespace

Vec3 camera_direction(const OrbitCamera& camera) { return direction(camera.yaw, camera.pitch); }

void set_camera_pose(OrbitCamera& camera, Vec3 eye, Vec3 forward,
                     const std::function<float(float, float)>& ground_height) {
    forward = normalized(forward, camera_direction(camera));
    camera.pitch = std::clamp(pitch_of(forward), -kSteepest, kSteepest);
    if (std::hypot(forward.x, forward.y) > 1e-4f) {
        camera.yaw = yaw_of(forward);
    }
    forward = camera_direction(camera);
    // The point looked at is where the view line meets the ground; level views keep the
    // distance.
    float distance = camera.distance;
    if (forward.z < -0.05f) {
        float ground = ground_height ? ground_height(eye.x, eye.y) : 0.0f;
        for (int i = 0; i < 3; ++i) {
            distance = std::max((eye.z - ground) / -forward.z, 1.0f);
            if (ground_height) {
                ground = ground_height(eye.x + forward.x * distance, eye.y + forward.y * distance);
            }
        }
    }
    camera.distance = distance;
    camera.target = eye + forward * distance;
}

void ScriptCameraDriver::place(const OrbitCamera& camera) {
    held_ = camera;
    shake_offset_ = {};
    moving_ = false;
    started_ = true;
}

void ScriptCameraDriver::apply(OrbitCamera& camera, const model::ScriptCamera& state,
                               const ScriptCameraScene& scene) {
    // The last shake is not the player's movement.
    camera.target = camera.target - shake_offset_;
    shake_offset_ = {};
    const double spin_seconds =
        state.spin_rate != 0 ? static_cast<double>(state.spin_angle / std::fabs(state.spin_rate)) : 0.0;
    if (!started_) {
        // A view that joins late does not replay what is over.
        started_ = true;
        held_ = camera;
        move_ = scene.time < state.move_started + static_cast<double>(state.seconds) ? state.move - 1 : state.move;
        spin_ = state.spin;
        spun_ = static_cast<float>(std::clamp(scene.time - state.spin_started, 0.0, spin_seconds)) *
                std::fabs(state.spin_rate);
    }
    if (scene.cutscene && !cutscene_) {
        saved_ = held_;
    }
    cutscene_ = scene.cutscene;

    if (state.move != move_) {
        move_ = state.move;
        restoring_ = state.restore;
        from_ = {held_.eye(), camera_direction(held_)};
        if (state.restore) {
            to_ = saved_ ? Pose{saved_->eye(), camera_direction(*saved_)} : from_;
        } else if (state.forward.x == 0 && state.forward.y == 0 && state.forward.z == 0) {
            to_ = from_;
        } else {
            to_ = {state.eye, state.forward};
        }
        moving_ = true;
    }

    const std::uint8_t locks = cutscene_ || moving_ ? model::kCameraLockAll : state.locks;
    if (locks & model::kCameraLockMove) {
        camera.target = held_.target;
    }
    if (locks & model::kCameraLockRotate) {
        camera.yaw = held_.yaw;
        camera.pitch = held_.pitch;
    }
    if (locks & model::kCameraLockZoom) {
        camera.distance = held_.distance;
    }

    if (moving_) {
        const float t = state.seconds > 0 ? static_cast<float>(std::clamp(
                                                (scene.time - state.move_started) / state.seconds, 0.0, 1.0))
                                          : 1.0f;
        const float s = t * t * (3 - 2 * t);
        const Vec3 eye = from_.eye + (to_.eye - from_.eye) * s;
        const float turn = std::remainder(yaw_of(to_.forward) - yaw_of(from_.forward),
                                          2 * std::numbers::pi_v<float>);
        const float yaw = yaw_of(from_.forward) + turn * s;
        const float pitch = pitch_of(from_.forward) + (pitch_of(to_.forward) - pitch_of(from_.forward)) * s;
        set_camera_pose(camera, eye, direction(yaw, pitch), scene.ground_height);
        if (t >= 1) {
            moving_ = false;
            if (restoring_ && saved_) {
                camera = *saved_;
            }
        }
    } else {
        const auto where = [&](std::uint32_t id) -> std::optional<Vec3> {
            return id != 0 && scene.object_position ? scene.object_position(id) : std::nullopt;
        };
        if (const auto at = where(state.follow)) {
            const Vec3 o = state.offset;
            // Without an offset the view keeps its distance and direction.
            if (o.x != 0 || o.y != 0 || o.z != 0) {
                const Vec3 eye = *at + o;
                set_camera_pose(camera, eye, normalized(*at - eye, camera_direction(camera)), scene.ground_height);
                camera.distance = std::max(std::hypot(o.x, o.y, o.z), 1.0f);
            }
            camera.target = *at;
        }
        if (state.look_at != state.follow) {
            if (const auto at = where(state.look_at)) {
                const Vec3 eye = held_.eye();
                set_camera_pose(camera, eye, normalized(*at - eye, camera_direction(camera)), scene.ground_height);
                camera.distance = std::max(std::hypot((eye - *at).x, (eye - *at).y, (eye - *at).z), 1.0f);
                camera.target = eye + camera_direction(camera) * camera.distance;
            }
        }
    }

    if (state.spin != spin_) {
        spin_ = state.spin;
        spun_ = 0;
    }
    if (!moving_ && state.spin_rate != 0) {
        const float angle = static_cast<float>(std::clamp(scene.time - state.spin_started, 0.0, spin_seconds)) *
                            std::fabs(state.spin_rate);
        // Counter-clockwise seen from above is towards smaller yaw here.
        camera.yaw -= std::copysign(std::max(angle - spun_, 0.0f), state.spin_rate);
        spun_ = angle;
    }

    constexpr float kRadians = model::kRadiansPerDegree;
    if (state.min_pitch >= 0) {
        camera.pitch = std::max(camera.pitch, state.min_pitch * kRadians);
    }
    if (state.max_pitch >= 0) {
        camera.pitch = std::min(camera.pitch, state.max_pitch * kRadians);
    }
    held_ = camera;

    const double since = scene.time - state.shake_started;
    if (state.shake != 0 && state.shake_enabled && since >= 0 && since < state.shake_seconds) {
        const float a = std::min(state.shake_strength * kShakeUnits, kMostShake);
        const auto t = static_cast<float>(since);
        shake_offset_ = {std::sin(t * 37) * a, std::cos(t * 29) * a, std::sin(t * 43) * a * 0.5f};
        camera.target = camera.target + shake_offset_;
    }
}

} // namespace oe::render
