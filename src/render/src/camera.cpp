#include "oe/render/camera.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::render {
namespace {

constexpr float kHalfPi = std::numbers::pi_v<float> / 2;
constexpr float kFrameMargin = 1.08f;

bool finite(float v) {
    return std::isfinite(v);
}

// Looking along +Y with +Z up: a quarter turn about X from the camera's own axes.
Quat level() {
    return axis_angle({1, 0, 0}, kHalfPi);
}

} // namespace

float Camera::half_height() const {
    return std::max(distance, kMinDistance) * std::tan(fov / 2);
}

float Camera::eye_distance() const {
    if (!orthographic) {
        return std::max(distance, kMinDistance);
    }
    return std::max(half_height() / std::tan(kOrthoFov / 2), kOrthoEye);
}

float Camera::lens_fov() const {
    return orthographic ? 2 * std::atan(half_height() / eye_distance()) : fov;
}

float Camera::near_plane() const {
    return std::max(0.05f, eye_distance() * 0.005f);
}

Mat4 Camera::view() const {
    const Vec3 r = right(), u = up(), back = forward() * -1.0f, at = eye();
    Mat4 m;
    m.m[0] = {r.x, r.y, r.z, -dot(r, at)};
    m.m[1] = {u.x, u.y, u.z, -dot(u, at)};
    m.m[2] = {back.x, back.y, back.z, -dot(back, at)};
    m.m[3] = {0, 0, 0, 1};
    return m;
}

Mat4 Camera::projection(float aspect) const {
    Mat4 out = perspective_reverse_z(lens_fov(), aspect, near_plane());
    if (!orthographic) { // added after the division by w = -z
        out.m[0][2] = -shift.x;
        out.m[1][2] = -shift.y;
    }
    return out;
}

void Camera::look_along(float yaw, float pitch) {
    orientation = unit(axis_angle({0, 0, 1}, -yaw) * level() * axis_angle({1, 0, 0}, -pitch));
}

float Camera::yaw() const {
    // The right axis stays level in an upright view, also straight up and down.
    const Vec3 r = right();
    return std::atan2(-r.y, r.x);
}

float Camera::pitch() const {
    return std::asin(std::clamp(-forward().z, -1.0f, 1.0f));
}

void Camera::orbit(float yaw, float pitch, Vec3 center) {
    if (!finite(yaw) || !finite(pitch) || (yaw == 0 && pitch == 0)) {
        return;
    }
    const Quat tilt = axis_angle(right(), -pitch);
    const Quat spin = axis_angle({0, 0, 1}, -yaw);
    const Quat turn = spin * tilt;
    pivot = center + rotate(turn, pivot - center);
    orientation = unit(turn * orientation);
    if (from_axis) {
        from_axis = orthographic = false;
    }
}

void Camera::tumble(float yaw, float pitch, Vec3 center) {
    if (!finite(yaw) || !finite(pitch) || (yaw == 0 && pitch == 0)) {
        return;
    }
    const Quat turn = axis_angle(up(), -yaw) * axis_angle(right(), -pitch);
    pivot = center + rotate(turn, pivot - center);
    orientation = unit(turn * orientation);
    if (from_axis) {
        from_axis = orthographic = false;
    }
}

void Camera::look_from(Quat axis_view) {
    orientation = unit(axis_view);
    if (!orthographic) {
        orthographic = from_axis = true;
    }
}

void Camera::set_orthographic(bool on) {
    orthographic = on;
    from_axis = false;
}

void Camera::pan(float dx, float dy, float view_height, float depth) {
    if (!finite(dx) || !finite(dy) || view_height <= 0) {
        return;
    }
    // World units per pixel where the grabbed point is. Orthographic: the same at any depth.
    const float away = orthographic ? eye_distance() : std::max(depth, kMinDistance);
    const float units = 2 * away * std::tan(lens_fov() / 2) / view_height;
    pivot = pivot - right() * (dx * units) + up() * (dy * units);
}

float Camera::depth_of(Vec3 point) const {
    return dot(point - eye(), forward());
}

Vec3 Camera::point_at(Vec2 at, Vec2 size, float depth) const {
    if (size.x <= 0 || size.y <= 0) {
        return pivot;
    }
    const float half = depth * std::tan(lens_fov() / 2);
    const float x = (2 * at.x / size.x - 1) * half * size.x / size.y;
    const float y = (1 - 2 * at.y / size.y) * half;
    return eye() + forward() * depth + right() * x + up() * y;
}

void Camera::zoom(float factor, Vec3 about, float min_distance, float max_distance) {
    if (!finite(factor) || factor <= 0) {
        return;
    }
    const float from = std::max(distance, kMinDistance);
    const float low = std::max(min_distance, kMinDistance);
    const float to = std::clamp(from * factor, low, std::max(max_distance, low));
    // Everything shrinks towards `about`, the eye with it: it does not move on screen.
    pivot = about + (pivot - about) * (to / from);
    distance = to;
}

void Camera::frame(const Aabb& box, float aspect) {
    const Vec3 center = (box.min + box.max) * 0.5f;
    if (!finite(center.x) || !finite(center.y) || !finite(center.z)) {
        return;
    }
    pivot = center;
    const float t = std::tan(fov / 2);
    const float wide = std::max(aspect, 0.01f);
    const Vec3 r = right(), u = up(), f = forward();
    float away = 0, half = 0;
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner{(i & 1) ? box.max.x : box.min.x, (i & 2) ? box.max.y : box.min.y,
                          (i & 4) ? box.max.z : box.min.z};
        const Vec3 o = corner - center;
        const float size = std::max(std::abs(dot(o, u)), std::abs(dot(o, r)) / wide) * kFrameMargin;
        half = std::max(half, size);
        // In perspective a nearer corner needs the eye further back.
        away = std::max(away, size / t - dot(o, f));
    }
    distance = std::max({orthographic ? half / t : away, kMinDistance, 1.0f});
}

void Camera::frame_sphere(Vec3 center, float radius) {
    pivot = center;
    distance = std::max(std::max(radius, 0.0f) / std::sin(fov / 2), kMinDistance);
}

void Camera::turn(float yaw, float pitch) {
    set_orthographic(false);
    const Vec3 from = eye();
    orbit(yaw, pitch);
    pivot = from + forward() * distance;
}

void Camera::slide(float right_by, float forward_by) {
    const float heading = yaw();
    const Vec3 f{std::sin(heading), std::cos(heading), 0};
    const Vec3 r{std::cos(heading), -std::sin(heading), 0};
    pivot = pivot + r * right_by + f * forward_by;
}

void CameraTransition::start(Camera& camera, const Camera& goal, float seconds) {
    if (seconds <= 0) {
        camera = goal;
        t_ = 1;
        return;
    }
    from_ = camera;
    to_ = goal;
    // The lens changes at once; the way there is the movement.
    camera.orthographic = goal.orthographic;
    camera.from_axis = goal.from_axis;
    camera.fov = goal.fov;
    last_ = camera;
    t_ = 0;
    seconds_ = seconds;
}

void CameraTransition::update(Camera& camera, float dt) {
    if (!active()) {
        return;
    }
    if (!(camera == last_)) {
        t_ = 1; // somebody else moved it
        return;
    }
    t_ = std::min(1.0f, t_ + dt / seconds_);
    if (t_ >= 1) {
        camera = to_;
        return;
    }
    const float s = t_ * t_ * (3 - 2 * t_);
    camera.pivot = from_.pivot + (to_.pivot - from_.pivot) * s;
    camera.orientation = slerp(from_.orientation, to_.orientation, s);
    // Evenly in zoom steps, however far apart.
    const float a = std::max(from_.distance, Camera::kMinDistance);
    camera.distance = a * std::pow(std::max(to_.distance, Camera::kMinDistance) / a, s);
    last_ = camera;
}

} // namespace oe::render
