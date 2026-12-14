#pragma once
// Cameras.

#include "oe/core/math.hpp"

namespace oe::render {

// A camera circling a target point. Yaw turns around +Z (0 = looking towards +Y),
// pitch is the angle below the horizon (positive looks down).
struct OrbitCamera {
    Vec3 target;
    float yaw = 0;      // radians
    float pitch = 0.5f; // radians
    float distance = 100;
    float vertical_fov = 0.9f; // radians

    Vec3 eye() const;
    Mat4 view() const;
    // Reversed-depth projection (see math.hpp); the near plane follows the distance.
    Mat4 projection(float aspect) const;
    // Moves the target in the ground plane, relative to the view direction.
    void pan(float right, float forward);
};

} // namespace oe::render
