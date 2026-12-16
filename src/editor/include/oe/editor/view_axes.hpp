#pragma once
// The axis views of the viewport (front, right, top and their opposites), as camera angles.

#include "oe/core/math.hpp"

#include <cstdint>
#include <optional>

namespace oe::editor {

enum class ViewSide : std::uint8_t { Front, Back, Right, Left, Top, Bottom };

struct ViewAngles {
    float yaw = 0, pitch = 0; // as render::OrbitCamera's
};

// The direction from what is looked at to the eye. A map's front is its south (Blender's -Y);
// a vehicle's is where it drives to (+X), and its right side is -Y.
Vec3 side_axis(ViewSide side, bool vehicle);
ViewSide opposite(ViewSide side);
// Looking at the target from `axis` (one of the six). From above and below the picture's up is
// north on a map and the vehicle's front.
ViewAngles view_from(Vec3 axis, bool vehicle);
// The axis the camera looks from, if it looks along one.
std::optional<Vec3> axis_of(ViewAngles angles);

} // namespace oe::editor
