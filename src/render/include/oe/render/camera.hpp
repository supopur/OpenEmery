#pragma once
// Cameras and the per-frame values a renderer needs.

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

// Everything a renderer needs for one frame besides the geometry.
struct FrameParams {
    Mat4 view;
    Mat4 projection;
    Vec3 eye;
    Vec3 sun_direction{-0.4f, -0.3f, -0.85f}; // direction the light travels
    Vec3 sun_color{0.85f, 0.82f, 0.75f};
    Vec3 ambient{0.42f, 0.44f, 0.48f};
    Vec4 clear_color{0.45f, 0.58f, 0.75f, 1};
    float fog_start = 1e30f; // world units from the eye; fog off by default
    float fog_end = 1e31f;
};

} // namespace oe::render
