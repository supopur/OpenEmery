#pragma once
// The navigation gizmo and its buttons in the viewport's top right corner, as Blender has them.
// What they do to the camera is the viewport controller's (oe/editor/viewport_controller.hpp).

#include "oe/editor/viewport_controller.hpp"

#include "imgui.h"

#include <array>

namespace oe::editor_app {

class ViewNav {
  public:
    // The gizmo and buttons over the picture at `from`. Submit before the picture's own item (they
    // take the pointer first). True if "Frame" was pressed.
    bool controls(render::Camera& camera, editor::ViewportController& view,
                  const editor::ViewportWorld& world, ImVec2 from, ImVec2 size, bool vehicle);
    void draw(ImDrawList& draw, const render::Camera& camera) const; // after the picture

  private:
    struct Dot {
        Vec3 axis;
        ImVec2 at;
        float depth = 0; // away from the eye
    };
    std::array<Dot, 6> dots(const render::Camera& camera) const;

    ImVec2 centre_{}, pressed_{};
    float arm_ = 0, dot_ = 0;
    bool hovered_ = false, dragged_ = false, shown_ = false;
};

} // namespace oe::editor_app
