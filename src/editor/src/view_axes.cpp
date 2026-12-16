#include "oe/editor/view_axes.hpp"

#include "oe/render/math.hpp"

#include <cmath>
#include <numbers>

namespace oe::editor {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
using render::operator*;

} // namespace

Vec3 side_axis(ViewSide side, bool vehicle) {
    const Vec3 front = vehicle ? Vec3{1, 0, 0} : Vec3{0, -1, 0};
    const Vec3 right = vehicle ? Vec3{0, -1, 0} : Vec3{1, 0, 0};
    switch (side) {
    case ViewSide::Front:
        return front;
    case ViewSide::Back:
        return front * -1.0f;
    case ViewSide::Right:
        return right;
    case ViewSide::Left:
        return right * -1.0f;
    case ViewSide::Top:
        return {0, 0, 1};
    default:
        return {0, 0, -1};
    }
}

ViewSide opposite(ViewSide side) {
    return static_cast<ViewSide>(static_cast<std::uint8_t>(side) ^ 1u);
}

ViewAngles view_from(Vec3 axis, bool vehicle) {
    if (std::abs(axis.z) > 0.5f) {
        return {vehicle ? kPi / 2 : 0.0f, axis.z > 0 ? kPi / 2 : -kPi / 2};
    }
    // The camera looks the other way: forward = (sin yaw, cos yaw).
    return {std::atan2(-axis.x, -axis.y), 0};
}

std::optional<Vec3> axis_of(ViewAngles angles) {
    constexpr float kClose = 1e-3f;
    if (std::abs(std::abs(angles.pitch) - kPi / 2) < kClose) {
        return Vec3{0, 0, angles.pitch > 0 ? 1.0f : -1.0f};
    }
    if (std::abs(angles.pitch) > kClose) {
        return std::nullopt;
    }
    const float x = -std::sin(angles.yaw), y = -std::cos(angles.yaw);
    if (std::abs(x) < kClose || std::abs(y) < kClose) {
        return Vec3{std::round(x), std::round(y), 0};
    }
    return std::nullopt;
}

} // namespace oe::editor
