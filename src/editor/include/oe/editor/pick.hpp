#pragma once
// What the pointer is over: shapes of elements (triangles, boxes, lines, points, areas) and the
// elements under a place of the viewport, nearest first. No GPU: the camera is its two matrices.

#include "oe/core/math.hpp"
#include "oe/editor/selection.hpp"
#include "oe/model/map.hpp"
#include "oe/render/mesh.hpp"

#include <functional>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::editor {

struct PickView {
    Mat4 view;       // world to camera (rigid), the camera looking along -Z
    Mat4 projection; // only its focal lengths are used: m[0][0] and m[1][1]
    Vec2 size;       // of the picture, in the units of the pointer
};

struct Ray {
    Vec3 origin, direction; // direction has length 1
};

// The ray through a place of the picture (from its top left).
Ray view_ray(const PickView& view, Vec2 at);
// Where a point of the world is in the picture; none behind the camera.
std::optional<Vec2> project(const PickView& view, Vec3 world);
// A line (or one point, as a segment of no length) on the screen, cut where it passes behind the
// camera.
void screen_segments(const PickView& view, const std::vector<Vec3>& points, bool closed,
                     std::vector<std::pair<Vec2, Vec2>>& out);
// Where the ray first goes below the terrain; none if it does not within `reach`.
std::optional<Vec3> ray_terrain(const model::Heightfield& terrain, const Ray& ray, float reach = 2e5f);

class PickShapes {
  public:
    // Triangles of a mesh placed in the world. The mesh must outlive the shapes.
    void add_mesh(ElementId id, const render::RenderMesh& mesh, const Mat4& world);
    void add_box(ElementId id, const Aabb& box); // for what has no mesh
    // A line or point, picked by its distance on the screen.
    void add_line(ElementId id, std::vector<Vec3> points, bool closed);
    // A flat area, picked anywhere inside it, after everything else.
    void add_area(ElementId id, std::vector<Vec3> points);
    // Takes an element's meshes and boxes out (its lines and areas stay): it has moved.
    void remove(ElementId id);
    // Takes away the lines and areas of an element (before it is given new ones).
    void remove_lines(ElementId id);
    void clear();
    // Room for this many meshes and boxes.
    void reserve(std::size_t count);

    // Whether an element has any shape.
    bool has(ElementId id) const;

    struct Hit {
        ElementId id;
        float distance = 0; // along the ray (triangles and boxes) or on the screen (lines)
    };
    // Elements at the pointer: lines and points within `reach` first (nearest on the screen), then
    // meshes and boxes along the ray, then areas. Each element once. `shown` filters; empty: all.
    std::vector<Hit> pick(const PickView& view, Vec2 at, float reach,
                          const std::function<bool(ElementId)>& shown = {}) const;
    // Meshes and boxes along a ray, nearest first. `meshes_only`: what has a surface, not the boxes
    // that stand in for things without one.
    std::vector<Hit> pick_ray(const Ray& ray, const std::function<bool(ElementId)>& shown = {},
                              bool meshes_only = false) const;
    // A point on the element's shape (the middle of its largest triangle, its box or first line
    // point); none without a shape. For checks: a ray or pointer at it must find the element.
    struct Target {
        Vec3 point, normal;
        bool on_screen_only = false; // a line or area: found by pointer, not by ray
    };
    std::optional<Target> target(ElementId id) const;

  private:
    struct Placed {
        ElementId id;
        const render::RenderMesh* mesh = nullptr; // null: a box
        Mat4 world, local;                        // and its inverse
        Aabb box;                                 // in the world
        bool gone = false;                        // removed: its place is free
    };
    struct Line {
        ElementId id;
        std::vector<Vec3> points;
        bool closed = false, area = false;
    };
    void insert(Placed placed);

    std::vector<Placed> placed_;
    std::unordered_multimap<std::uint64_t, std::uint32_t> by_id_; // into placed_
    std::vector<std::uint32_t> free_;
    std::vector<Line> lines_;
};

} // namespace oe::editor
