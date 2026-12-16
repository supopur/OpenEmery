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

    // Mouse controls shared by oe-viewer and oe-editor; dx and dy are the pointer's movement.
    void drag_orbit(float dx, float dy); // turns around the target
    void drag_pan(float dx, float dy);   // pan(), scaled by the distance
    // Closer by `steps` of the wheel (negative: away), kept within the limits.
    void zoom(float steps, float min_distance, float max_distance);
    // Looks at a sphere from the front left and above, all of it in view.
    void frame(Vec3 center, float radius);

    // Flying: the eye moves and turns, and the target goes with it.
    void look(float dx, float dy);                  // turns around the eye
    void fly(float right, float forward, float up); // along the view; up is world up
};

} // namespace oe::render
