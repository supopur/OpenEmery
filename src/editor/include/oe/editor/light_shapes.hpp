#pragma once
// Edit mode of the light editor (docs/editor.md "Edit mode"): the lit polygons and the ground glow
// of one light or lamp, and what can be done with the corners selected on them. Works on plain
// values; LightEdit::set_shapes() and set_lamp_shapes() put the result into the document.
//
// Every operation returns the corners that are selected after it.

#include "oe/core/math.hpp"
#include "oe/editor/pick.hpp"
#include "oe/model/light.hpp"

#include <compare>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace oe::editor {

struct LightShapes {
    std::vector<model::LitPolygon> polygons;
    std::optional<model::GroundGlow> glow;
    bool operator==(const LightShapes&) const = default;
};

inline constexpr int kGlowShape = -1; // the ground glow, among the polygons' numbers

struct ShapePoint {
    int shape = 0; // of the polygons, or kGlowShape
    int point = 0;
    auto operator<=>(const ShapePoint&) const = default;
};
using ShapePoints = std::vector<ShapePoint>; // sorted, each once

std::size_t shape_size(const LightShapes& shapes, int shape); // corners; 0: there is no such shape
Vec3* shape_point(LightShapes& shapes, ShapePoint p);         // null: there is none
const Vec3* shape_point(const LightShapes& shapes, ShapePoint p);

bool has_point(const ShapePoints& points, ShapePoint p);
ShapePoints all_points(const LightShapes& shapes);
ShapePoints points_of(const LightShapes& shapes, int shape);
// The shapes with a corner among `points`, in order.
std::vector<int> touched_shapes(const ShapePoints& points);
// The shapes with every corner among `points`.
std::vector<int> whole_shapes(const LightShapes& shapes, const ShapePoints& points);
void add_points(ShapePoints& points, const ShapePoints& more);
void remove_points(ShapePoints& points, const ShapePoints& less);
// Takes out what is not there (any more).
void prune_points(const LightShapes& shapes, ShapePoints& points);

std::optional<Vec3> middle_of(const LightShapes& shapes, const ShapePoints& points);
// The direction a shape faces, of length 1; none for corners on one line.
std::optional<Vec3> shape_normal(const LightShapes& shapes, int shape);
// Axes to hold a transform to, as columns: X along the shape and level, Y up it, Z out of it.
Mat3 shape_axes(const LightShapes& shapes, int shape);

void move_points(LightShapes& shapes, const ShapePoints& points, const std::function<Vec3(Vec3)>& to);

// The corners go; a polygon left with fewer than three goes, and the glow if all four are selected
// (it always has four). `glow_kept`: some of the glow's corners were selected and stay.
void delete_points(LightShapes& shapes, const ShapePoints& points, bool* glow_kept = nullptr);
// A corner on the edge from `edge` to the next one. None if the polygon is full or it is the glow.
std::optional<ShapePoint> insert_point(LightShapes& shapes, ShapePoint edge, Vec3 at);
// A corner in the middle of every edge with both ends selected.
ShapePoints subdivide(LightShapes& shapes, const ShapePoints& points);
// Each selected run of corners is doubled, the copies between the old ones: pulling them out grows
// the polygon by that edge. Polygons selected whole, or without room, and the glow are left out:
// empty if nothing could be extruded.
ShapePoints extrude(LightShapes& shapes, const ShapePoints& points);

// Polygons made of the selected corners, three or more of each. The glow gives none.
std::vector<model::LitPolygon> copy_polygons(const LightShapes& shapes, const ShapePoints& points);
// As many as there is room for.
ShapePoints paste_polygons(LightShapes& shapes, const std::vector<model::LitPolygon>& polygons);
// Turned over to the vehicle's other side (y), so that they still face out of it.
std::vector<model::LitPolygon> mirrored(std::vector<model::LitPolygon> polygons);
// Every corner of the touched shapes onto the plane that fits the shape best.
void flatten(LightShapes& shapes, const ShapePoints& points);

// A rectangle of the plane through `from` that faces `normal`, with `to` as the opposite corner; its
// sides are level and upright (or along the vehicle on a level plane). Empty if it has no area.
std::vector<Vec3> plane_rectangle(Vec3 from, Vec3 to, Vec3 normal);

// What is under the pointer: a corner within `reach` first, then an edge, then a polygon's inside.
struct ShapeHit {
    enum class Kind { Point, Edge, Face } kind = Kind::Point;
    int shape = 0;
    int point = 0;  // the corner, or the edge from it to the next
    Vec3 place;     // on the corner or edge
    ShapePoints points(const LightShapes& shapes) const; // what a click selects
};
std::optional<ShapeHit> pick_shape(const PickView& view, const LightShapes& shapes, Vec2 pointer, float reach);
// The corners inside a box of the picture.
ShapePoints points_in_box(const PickView& view, const LightShapes& shapes, Vec2 a, Vec2 b);

} // namespace oe::editor
