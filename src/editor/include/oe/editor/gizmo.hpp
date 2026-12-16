#pragma once
// The move, rotate and scale gizmos: where their handles are, which one is under the pointer and
// what dragging it means. No GPU: the user interface draws the shapes as lines over the picture.

#include "oe/editor/pick.hpp"
#include "oe/editor/transform.hpp"

#include <vector>

namespace oe::editor {

enum class Tool : std::uint8_t { Select, Move, Rotate, Scale };

// An axis, a plane (by its two axes) or all of them.
enum class Handle : std::uint8_t { None, X, Y, Z, XY, YZ, ZX, All };

struct Gizmo {
    Vec3 pivot;
    Mat3 axes;      // its columns: the world's, or the primary object's own
    float size = 1; // of an arrow, in the world
};

// The length in the world that shows `pixels` long at `pivot`.
float gizmo_size(const PickView& view, Vec3 pivot, float pixels);

struct HandleShape {
    Handle handle = Handle::None;
    std::vector<Vec3> points;
    bool closed = false;
};
std::vector<HandleShape> gizmo_shapes(const Gizmo& gizmo, Tool tool);

// The handle within `reach` of the pointer; None if there is none.
Handle pick_handle(const PickView& view, const Gizmo& gizmo, Tool tool, Vec2 pointer, float reach);

struct Snapping {
    float move = 0;  // grid step in units; 0: off
    float angle = 0; // radians
    float scale = 0; // step of the factor
};

// One drag of a handle, from where it was grabbed.
class GizmoDrag {
  public:
    GizmoDrag(const PickView& view, const Gizmo& gizmo, Tool tool, Handle handle, Vec2 pointer);
    // The whole motion since the grab. Moving along the world's axes snaps the pivot to the grid;
    // along other axes the distance moved is snapped.
    Motion motion(const PickView& view, Vec2 pointer, const Snapping& snapping) const;
    Handle handle() const { return handle_; }
    Tool tool() const { return tool_; }
    const Gizmo& gizmo() const { return gizmo_; } // as grabbed

  private:
    // Along the axis, or on the plane, under the pointer; none if the view cannot tell.
    std::optional<float> along(const PickView& view, Vec2 pointer, Vec3 axis) const;
    std::optional<Vec3> on_plane(const PickView& view, Vec2 pointer, Vec3 normal) const;
    float angle_of(const PickView& view, Vec2 pointer) const;

    Gizmo gizmo_;
    Tool tool_;
    Handle handle_;
    Vec2 grabbed_;
    float start_along_ = 0;
    Vec3 start_point_;
    float start_angle_ = 0;
};

} // namespace oe::editor
