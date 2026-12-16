#pragma once
// The math of placing things: turning, scaling and moving a Placement, snapping, aligning and
// distributing. Game units (about 50 to a metre), Z up, angles in radians unless named.

#include "oe/editor/map_document.hpp"

#include <span>
#include <vector>

namespace oe::editor {

inline constexpr float kUnitsPerMetre = 50;

Mat3 multiply(const Mat3& a, const Mat3& b);
Vec3 multiply(const Mat3& a, Vec3 v);
// A turn about an axis (right hand: counter-clockwise seen from the tip of the axis).
Mat3 rotation_about(Vec3 axis, float radians);
// The object's own axis in the world, of length 1 (a column of the stored rotation).
Vec3 object_axis(const Mat3& rotation, int axis);
// The model-to-world matrix: scaled along its own axes, turned, then moved.
Mat4 object_matrix(const Placement& p);

// Degrees about X (roll), Y (tilt) and Z (heading), applied in that order.
Vec3 euler_degrees(const Mat3& rotation);
Mat3 from_euler_degrees(Vec3 degrees);

// The box around a box moved by a matrix.
Aabb moved_box(const Aabb& box, const Mat4& by);

// What one step of a gizmo or a numeric field does to a placement. The three are applied in the
// order scale, turn, move; `pivot` is what turning and scaling leave where it is.
struct Motion {
    Vec3 move;
    Vec3 axis{0, 0, 1}; // of the turn, in the world
    float angle = 0;
    Vec3 factors{1, 1, 1}; // along the object's own axes

    bool none() const { return move == Vec3{} && angle == 0 && factors == Vec3{1, 1, 1}; }
};
// `local`: the box of the object's model in its own space, if known; then the new bounds are
// exact. Without it the old bounds are moved along, which grows them when turning.
Placement moved(const Placement& from, const Motion& motion, Vec3 pivot, const Aabb* local);

// The nearest multiple of `step`; the value itself for a step of 0 or less.
float snap(float value, float step);
Vec3 snap(Vec3 value, float step);

enum class Align : std::uint8_t { Min, Center, Max };
// The move of each box that makes its near side, middle or far side along `axis` (0, 1, 2) equal
// to that of `to`.
std::vector<Vec3> align_offsets(std::span<const Aabb> boxes, int axis, Align how, const Aabb& to);
// The moves that space the boxes evenly along `axis`: their middles, or the gaps between them
// (`by_gaps`). The first and the last (by middle) stay.
std::vector<Vec3> distribute_offsets(std::span<const Aabb> boxes, int axis, bool by_gaps);

} // namespace oe::editor
