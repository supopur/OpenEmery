#include "oe/render/camera.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::render {
namespace {

constexpr float kRadiansPerPixel = 0.005f;
constexpr float kPanPerPixel = 0.0015f; // of the distance
constexpr float kMaxPitch = 1.5f;       // short of straight up and down

Vec3 forward_of(float yaw, float pitch) {
    const float cp = std::cos(pitch);
    return {std::sin(yaw) * cp, std::cos(yaw) * cp, -std::sin(pitch)};
}

} // namespace

Vec3 OrbitCamera::eye() const {
    return target - forward_of(yaw, pitch) * distance;
}

Mat4 OrbitCamera::view() const {
    // The camera's own up, which is also right when looking straight down or up.
    const float sp = std::sin(pitch);
    return look_at(eye(), target, Vec3{std::sin(yaw) * sp, std::cos(yaw) * sp, std::cos(pitch)});
}

float OrbitCamera::lens_factor() const {
    return std::tan(kDefaultFov / 2) / std::tan(vertical_fov / 2);
}

void OrbitCamera::set_lens(float fov) {
    distance /= lens_factor();
    vertical_fov = fov;
    distance *= lens_factor();
}

Mat4 OrbitCamera::projection(float aspect) const {
    return perspective_reverse_z(vertical_fov, aspect, std::max(0.05f, distance * 0.01f));
}

void OrbitCamera::pan(float right, float forward) {
    const Vec3 f{std::sin(yaw), std::cos(yaw), 0};
    const Vec3 r{std::cos(yaw), -std::sin(yaw), 0};
    target = target + r * right + f * forward;
}

void OrbitCamera::drag_orbit(float dx, float dy) {
    yaw += dx * kRadiansPerPixel;
    pitch = std::clamp(pitch + dy * kRadiansPerPixel, -kMaxPitch, kMaxPitch);
}

void OrbitCamera::drag_pan(float dx, float dy) {
    const float scale = logical_distance() * kPanPerPixel;
    pan(-dx * scale, dy * scale);
}

void OrbitCamera::zoom(float steps, float min_distance, float max_distance) {
    const float factor = lens_factor();
    distance = std::clamp(distance * std::pow(0.88f, steps), min_distance * factor, max_distance * factor);
}

void OrbitCamera::frame(Vec3 center, float radius) {
    target = center;
    yaw = 35 * std::numbers::pi_v<float> / 180;
    pitch = 20 * std::numbers::pi_v<float> / 180;
    distance = radius / std::sin(vertical_fov * 0.5f);
}

void OrbitCamera::look(float dx, float dy) {
    const Vec3 from = eye();
    drag_orbit(dx, dy);
    target = from + forward_of(yaw, pitch) * distance;
}

void OrbitCamera::fly(float right, float forward, float up) {
    const Vec3 r{std::cos(yaw), -std::sin(yaw), 0};
    target = target + r * right + forward_of(yaw, pitch) * forward + Vec3{0, 0, up};
}

} // namespace oe::render
