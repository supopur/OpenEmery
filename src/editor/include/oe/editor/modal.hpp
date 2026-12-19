#pragma once
// Blender's transform keys: G grabs, R turns and S scales what is selected. It follows the pointer
// until it is confirmed or cancelled. X, Y or Z holds it to an axis (Shift: to the plane without
// that axis), and a typed number gives the exact amount. No GPU and no interface: an editor feeds it
// keys and the pointer and applies the motion it returns.

#include "oe/editor/gizmo.hpp"

#include <optional>
#include <string>

namespace oe::editor {

enum class ModalKind : std::uint8_t { Grab, Rotate, Scale };

class ModalTransform {
  public:
    // `axes`: the columns X, Y, Z hold to (the world's, or the primary object's own).
    ModalTransform(ModalKind kind, Vec3 pivot, const Mat3& axes, Vec2 pointer)
        : kind_(kind), pivot_(pivot), axes_(axes), start_(pointer) {}

    // A prototype and a map can use different distances for one metre.
    void set_units_per_metre(float units) { units_per_metre_ = units > 0 ? units : kUnitsPerMetre; }
    ModalKind kind() const { return kind_; }
    Vec3 pivot() const { return pivot_; }
    int axis() const { return axis_; }    // 0, 1, 2 for X, Y, Z; -1: free
    bool plane() const { return plane_; } // every axis but axis()
    // As on a map: seen from above, a free grab moves on the ground and a free turn changes the
    // heading. Seen from the side, and without this, both work across the screen, as in Blender.
    void keep_on_ground(bool on) { ground_ = on; }
    // The direction of X, Y or Z.
    Vec3 axis_direction(int axis) const;
    // X, Y or Z was pressed. The same again: free. A turn ignores `plane`.
    void constrain(int axis, bool plane);

    // A typed character: a digit, '.' or ',' for the decimal point, '-' turns the sign round.
    void type(char c);
    void erase(); // the last character
    // The number typed so far: metres, degrees or a factor. None until there is a digit.
    std::optional<float> typed() const;

    // The motion from where it started, with the pointer where it is now.
    Motion motion(const PickView& view, Vec2 pointer, const Snapping& snapping) const;
    // For the viewport's corner: "Grab X: 1.50 m".
    std::string status(const Motion& motion) const;

  private:
    bool seen_from_above(const PickView& view) const;
    Vec3 grab(const PickView& view, Vec2 pointer, float snap_step) const;
    float turn(const PickView& view, Vec2 pointer, Vec3 about) const;

    float units_per_metre_ = kUnitsPerMetre;
    ModalKind kind_;
    Vec3 pivot_;
    Mat3 axes_;
    Vec2 start_;
    int axis_ = -1;
    bool plane_ = false;
    bool ground_ = false;
    std::string text_; // what was typed
};

} // namespace oe::editor
