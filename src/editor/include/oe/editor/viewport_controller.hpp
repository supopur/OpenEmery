#pragma once
// The viewport's input layer: what the mouse, a touchpad and the keys do to the camera
// (render/camera.hpp), as in Blender. No ImGui and no SDL, so that it is unit-tested; the interface
// fills the structs below and calls the operations.
//
// Mouse: middle button orbits, with Shift it pans, with Ctrl it zooms; the wheel zooms.
// Touchpad: two fingers orbit, with Shift they pan, with Ctrl they zoom; a pinch zooms.

#include "oe/editor/view_axes.hpp"
#include "oe/render/camera.hpp"

#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace oe::editor {

struct ViewportOptions {
    bool trackball = false;       // instead of the turntable that keeps Z up
    bool zoom_to_pointer = false; // instead of towards the middle
    bool orbit_selection = false; // around the selected objects' middle
    bool auto_depth = false;      // orbit, pan and zoom about what is under the pointer
    bool smooth = true;           // view changes glide

    bool operator==(const ViewportOptions&) const = default;
};

// What the viewport got this frame.
struct ViewportInput {
    Vec2 pointer, size;                  // pixels, from the picture's top left
    Vec2 drag;                           // the pointer's movement while `middle`
    bool middle = false;                 // the middle button, held since it went down on the picture
    Vec2 scroll;                         // over the picture: wheel notches or two fingers
    bool touchpad = false;               // the scroll is two fingers'
    float pinch = 1;                     // over the picture: how much apart the fingers got
    bool shift = false, command = false; // command: Ctrl or Cmd
    double time = 0;                     // seconds
};

// What the camera may turn and zoom towards.
struct ViewportWorld {
    std::optional<Vec3> selection;                       // its middle
    std::function<std::optional<Vec3>(Vec2)> surface_at; // the point under a pixel
    // Where a look from the eye (a direction of length 1) meets the ground, seen from above it.
    std::function<std::optional<Vec3>(Vec3 eye, Vec3 direction)> ground_along;
    float min_distance = 1, max_distance = 1e9f;
};

// Fly navigation, a frame of it.
struct FlyInput {
    Vec2 look;                            // the pointer's movement
    float right = 0, forward = 0, up = 0; // -1..1; up is the world's
    bool fast = false, slow = false;
    float wheel = 0; // changes the speed
    float dt = 0;
};

class ViewportController {
  public:
    ViewportOptions options;

    void input(render::Camera& camera, const ViewportInput& in, const ViewportWorld& world);

    // --- The operations of the keys and the gizmo. Pixels are the pointer's movement.
    void orbit(render::Camera& camera, Vec2 pixels, const ViewportWorld& world);
    void pan(render::Camera& camera, Vec2 pixels, float view_height);
    void zoom(render::Camera& camera, float notches, const ViewportWorld& world); // towards the middle
    void orbit_step(render::Camera& camera, float yaw, float pitch, const ViewportWorld& world);
    void look_from(render::Camera& camera, ViewSide side, bool vehicle);
    void look_opposite(render::Camera& camera, bool vehicle); // from anywhere else: the front
    void toggle_orthographic(render::Camera& camera);
    // Something (framing) has just moved the camera in one step: glide there from `before`.
    void glide(render::Camera& camera, const render::Camera& before);
    void update(render::Camera& camera, float dt);
    bool gliding() const { return transition_.active(); }
    // Where the camera is heading: itself when nothing is under way.
    render::Camera goal(const render::Camera& camera) const { return transition_.goal(camera); }
    // Another view: nothing under way any more; the options stay.
    void reset() {
        const ViewportOptions kept = options;
        *this = {};
        options = kept;
    }

    // --- Fly navigation.
    bool flying() const { return flying_; }
    void start_flying(render::Camera& camera);
    void fly(render::Camera& camera, const FlyInput& in, const ViewportWorld& world);
    void stop_flying(render::Camera& camera, bool keep); // !keep: back to where it began

    // What changed, for the log: "view: top", "view: perspective"; "" since the last call.
    std::string take_message() { return std::exchange(message_, {}); }

  private:
    void turn(render::Camera& camera, float yaw, float pitch, Vec3 center) const;
    Vec3 orbit_center(const render::Camera& camera, const ViewportWorld& world,
                      std::optional<Vec2> pointer) const;
    void zoom_about(render::Camera& camera, float factor, Vec2 pointer, Vec2 size,
                    const ViewportWorld& world) const;
    void note_lens(bool was_orthographic, bool is_orthographic);

    render::CameraTransition transition_;
    std::string message_;
    // The drag or scroll under way: what it turns around, and how deep the grabbed point is.
    bool dragging_ = false;
    double scrolled_ = -1e9;
    std::optional<Vec3> center_;
    std::optional<float> depth_;
    bool flipped_ = false; // upside down when it began: turning goes the other way round

    bool flying_ = false;
    render::Camera before_flight_;
    float speed_ = 1;
};

// Puts the pivot on `ground`, a point straight ahead of the eye, without changing the picture: a zoom
// then ends at the ground and not at wherever the pivot floated. Nothing without a ground, beyond
// `max_distance`, or in an orthographic view, where the distance is the scale.
void pivot_on_ground(render::Camera& camera, std::optional<Vec3> ground, float max_distance);

// The axis view the camera looks from, if it looks along one.
std::optional<ViewSide> side_of(const render::Camera& camera, bool vehicle);

} // namespace oe::editor
