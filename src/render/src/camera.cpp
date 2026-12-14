#include "oe/render/camera.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {

Vec3 OrbitCamera::eye() const {
    const float cp = std::cos(pitch);
    const Vec3 forward{std::sin(yaw) * cp, std::cos(yaw) * cp, -std::sin(pitch)};
    return target - forward * distance;
}

Mat4 OrbitCamera::view() const {
    return look_at(eye(), target, Vec3{0, 0, 1});
}

Mat4 OrbitCamera::projection(float aspect) const {
    return perspective_reverse_z(vertical_fov, aspect, std::max(0.05f, distance * 0.01f));
}

void OrbitCamera::pan(float right, float forward) {
    const Vec3 f{std::sin(yaw), std::cos(yaw), 0};
    const Vec3 r{std::cos(yaw), -std::sin(yaw), 0};
    target = target + r * right + f * forward;
}

} // namespace oe::render
