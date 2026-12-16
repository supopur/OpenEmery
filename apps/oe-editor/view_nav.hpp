#pragma once
// The viewport's view navigation, as Blender has it: axis views that switch to an orthographic
// (narrow lens) view until the view is orbited again, and the navigation gizmo with its buttons
// in the top right corner.

#include "oe/editor/view_axes.hpp"
#include "oe/render/camera.hpp"

#include "imgui.h"

#include <array>
#include <string>
#include <utility>

namespace oe::editor_app {

class ViewNav {
  public:
    // Turns to look at the target from `axis` (editor::side_axis).
    void look_from(render::OrbitCamera& camera, Vec3 axis, bool vehicle);
    // The other side of the current axis view; the front from anywhere else.
    void look_opposite(render::OrbitCamera& camera, bool vehicle);
    void orbit_step(render::OrbitCamera& camera, float yaw, float pitch);
    void toggle_ortho(render::OrbitCamera& camera);
    void perspective(render::OrbitCamera& camera); // flying needs one
    // Turns towards the chosen view; an orbit ends an orthographic view that look_from() began.
    void update(render::OrbitCamera& camera, float dt);
    void reset() { *this = {}; } // another view
    // What changed, for the log: "view: top", "view: perspective"; "" since the last call.
    std::string take_message() { return std::exchange(message_, {}); }

    // The gizmo and buttons over the picture at `from`. Submit before the picture's own item (they
    // take the pointer first). True if "Frame" was pressed.
    bool controls(render::OrbitCamera& camera, ImVec2 from, ImVec2 size, bool vehicle, float zoom_min,
                  float zoom_max);
    void draw(ImDrawList& draw, const render::OrbitCamera& camera) const; // after the picture

  private:
    struct Dot {
        Vec3 axis;
        ImVec2 at;
        float depth = 0; // away from the eye
    };
    std::array<Dot, 6> dots(const render::OrbitCamera& camera) const;
    void turn_to(render::OrbitCamera& camera, editor::ViewAngles to);

    std::string message_;
    bool auto_ortho_ = false; // look_from() switched the lens
    editor::ViewAngles at_;   // where the last axis view looks
    bool turning_ = false;
    float t_ = 0;
    editor::ViewAngles from_, to_, last_;
    ImVec2 centre_{}, pressed_{};
    float arm_ = 0, dot_ = 0;
    bool hovered_ = false, dragged_ = false, shown_ = false;
};

} // namespace oe::editor_app
