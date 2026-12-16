#pragma once
// Cameras.

#include "oe/core/math.hpp"

namespace oe::render {

// A camera circling a target point. Yaw turns around +Z (0 = looking towards +Y),
// pitch is the angle below the horizon (positive looks down).
struct OrbitCamera {
    static constexpr float kDefaultFov = 0.9f;  // radians
    static constexpr float kNarrowFov = 0.012f; // so little perspective that it reads as none

    Vec3 target;
    float yaw = 0;      // radians
    float pitch = 0.5f; // radians
    float distance = 100;
    float vertical_fov = kDefaultFov; // radians

    // A narrow lens stands far back and sees the same: the editor's orthographic views.
    // `distance` is the eye's, so it grows with it.
    bool narrow() const { return vertical_fov < 0.1f; }
    void set_lens(float fov);
    // How far back this lens stands compared with the default one, and the distance as the
    // default one would have it: what zoom limits and speeds are in.
    float lens_factor() const;
    float logical_distance() const { return distance / lens_factor(); }

    Vec3 eye() const;
    Mat4 view() const;
    // Reversed-depth projection (see math.hpp); the near plane follows the distance.
    Mat4 projection(float aspect) const;
    // Moves the target in the ground plane, relative to the view direction.
    void pan(float right, float forward);

    // Mouse controls shared by oe-viewer and oe-editor; dx and dy are the pointer's movement.
    void drag_orbit(float dx, float dy); // turns around the target
    void drag_pan(float dx, float dy);   // pan(), scaled by the distance
    // Closer by `steps` of the wheel (negative: away), kept within the limits (as of the
    // default lens).
    void zoom(float steps, float min_distance, float max_distance);
    // Looks at a sphere from the front left and above, all of it in view.
    void frame(Vec3 center, float radius);

    // Flying: the eye moves and turns, and the target goes with it.
    void look(float dx, float dy);                  // turns around the eye
    void fly(float right, float forward, float up); // along the view; up is world up
};

} // namespace oe::render
