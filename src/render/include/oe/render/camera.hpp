#pragma once
// The camera of the viewer and the editor's viewport, modelled on how Blender's 3D viewport
// behaves: it looks at a pivot from a distance with a free orientation, in perspective or
// orthographic. No input here: programs map their devices to these operations.

#include "oe/core/math.hpp"
#include "oe/render/math.hpp"

namespace oe::render {

struct Camera {
    static constexpr float kDefaultFov = 0.9f; // radians, vertical
    // Orthographic is drawn with a lens so long that it has no visible perspective: at most this
    // wide, from at least kOrthoEye away. Lighting, fog and culling keep their one kind of matrix.
    static constexpr float kOrthoFov = 0.012f;
    static constexpr float kOrthoEye = 60000; // world units: nothing of a map is behind the eye
    static constexpr float kMinDistance = 0.01f;

    Vec3 pivot;              // what the view turns around: its middle
    float distance = 100;    // eye to pivot in perspective; in both, what is framed follows it
    Quat orientation;        // camera to world; it looks along its -Z, +X right, +Y up
    float fov = kDefaultFov; // of the perspective lens
    Vec2 shift;              // moves the whole picture, in halves of its width and height (perspective)
    bool orthographic = false;
    bool from_axis = false; // orthographic because of an axis view: orbiting ends that

    Camera() { look_along(0, 0.5f); }
    bool operator==(const Camera&) const = default;

    Vec3 right() const { return rotate(orientation, {1, 0, 0}); }
    Vec3 up() const { return rotate(orientation, {0, 1, 0}); }
    Vec3 forward() const { return rotate(orientation, {0, 0, -1}); }

    // Half the height of what is seen at the pivot: the orthographic scale.
    float half_height() const;
    // What the matrices use: the lens and how far back the eye stands.
    float lens_fov() const;
    float eye_distance() const;
    Vec3 eye() const { return pivot - forward() * eye_distance(); }
    float near_plane() const;
    Mat4 view() const;
    Mat4 projection(float aspect) const; // reversed depth without a far plane (math.hpp)

    // An upright view: yaw turns around +Z (0 looks towards +Y, positive towards +X), pitch is the
    // angle below the horizon.
    void look_along(float yaw, float pitch);
    float yaw() const;
    float pitch() const;

    // --- Turning. An orthographic view that an axis view began returns to perspective.
    // Turntable: `yaw` around the world's Z, `pitch` (down) around the view's right. Z stays up,
    // and nothing stops it at the poles.
    void orbit(float yaw, float pitch) { orbit(yaw, pitch, pivot); }
    // The same around another point, which stays where it is on screen.
    void orbit(float yaw, float pitch, Vec3 center);
    // Trackball: around the view's own up (`yaw`) and right (`pitch`).
    void tumble(float yaw, float pitch, Vec3 center);
    // The view from an axis: that orientation, orthographic until the next orbit.
    void look_from(Quat axis_view);
    void set_orthographic(bool on);

    // --- Moving.
    // The pointer moved by (dx, dy) pixels in a picture `view_height` pixels high: what was under
    // it, `depth` away along the view, stays under it. Moves in the screen's plane.
    void pan(float dx, float dy, float view_height, float depth);
    void pan(float dx, float dy, float view_height) { pan(dx, dy, view_height, distance); }
    float depth_of(Vec3 point) const; // along the view, from the eye (orthographic: from the pivot's)
    // The point `depth` away under a pixel; `at` from the picture's top left.
    Vec3 point_at(Vec2 at, Vec2 size, float depth) const;
    // Multiplies the distance, within the limits; `about` stays where it is on screen.
    void zoom(float factor, Vec3 about, float min_distance = kMinDistance, float max_distance = 1e9f);
    void zoom(float factor, float min_distance = kMinDistance, float max_distance = 1e9f) {
        zoom(factor, pivot, min_distance, max_distance);
    }

    // --- Framing. Both keep the orientation and the lens.
    // The whole box fully in view in a picture of this aspect (width / height).
    void frame(const Aabb& box, float aspect);
    void frame_sphere(Vec3 center, float radius);

    // --- Flying: the eye turns and moves, and the pivot goes with it. Needs perspective.
    void turn(float yaw, float pitch);         // around the eye
    void move(Vec3 by) { pivot = pivot + by; } // world units
    void slide(float right, float forward);    // over the ground, relative to the heading
};

// A short way from one view to another; anything else that writes the camera ends it.
class CameraTransition {
  public:
    static constexpr float kSeconds = 0.2f;

    // Goes from where `camera` is to `goal`; 0 seconds: there at once.
    void start(Camera& camera, const Camera& goal, float seconds = kSeconds);
    void update(Camera& camera, float dt);
    void stop() { t_ = 1; }
    bool active() const { return t_ < 1; }
    // Where the camera is heading: itself when nothing is under way.
    const Camera& goal(const Camera& camera) const { return active() && camera == last_ ? to_ : camera; }

  private:
    Camera from_, to_, last_;
    float t_ = 1, seconds_ = kSeconds;
};

} // namespace oe::render
