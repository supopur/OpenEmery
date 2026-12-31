#include "oe/editor/light_shapes.hpp"

#include "oe/model/light_setup.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace oe::editor {
namespace {

using render::operator+;
using render::operator-;
using render::operator*;
using render::cross;
using render::dot;

float length(Vec3 v) {
    return std::sqrt(dot(v, v));
}

std::size_t next_of(std::size_t k, std::size_t size) {
    return (k + 1) % size;
}

bool is_polygon(const LightShapes& shapes, int shape) {
    return shape >= 0 && static_cast<std::size_t>(shape) < shapes.polygons.size();
}

ShapePoint point_at(int shape, std::size_t k) {
    return {shape, static_cast<int>(k)};
}

template <class F> void each_shape(const LightShapes& shapes, F&& f) {
    if (shapes.glow) {
        f(kGlowShape);
    }
    for (std::size_t s = 0; s < shapes.polygons.size(); ++s) {
        f(static_cast<int>(s));
    }
}

} // namespace

std::size_t shape_size(const LightShapes& shapes, int shape) {
    if (shape == kGlowShape) {
        return shapes.glow ? shapes.glow->corners.size() : 0;
    }
    return is_polygon(shapes, shape) ? shapes.polygons[static_cast<std::size_t>(shape)].points.size() : 0;
}

const Vec3* shape_point(const LightShapes& shapes, ShapePoint p) {
    if (p.point < 0 || static_cast<std::size_t>(p.point) >= shape_size(shapes, p.shape)) {
        return nullptr;
    }
    const auto k = static_cast<std::size_t>(p.point);
    return p.shape == kGlowShape ? &shapes.glow->corners[k]
                                 : &shapes.polygons[static_cast<std::size_t>(p.shape)].points[k];
}

Vec3* shape_point(LightShapes& shapes, ShapePoint p) {
    return const_cast<Vec3*>(shape_point(static_cast<const LightShapes&>(shapes), p));
}

bool has_point(const ShapePoints& points, ShapePoint p) {
    return std::binary_search(points.begin(), points.end(), p);
}

ShapePoints points_of(const LightShapes& shapes, int shape) {
    ShapePoints out;
    for (std::size_t k = 0; k < shape_size(shapes, shape); ++k) {
        out.push_back(point_at(shape, k));
    }
    return out;
}

ShapePoints all_points(const LightShapes& shapes) {
    ShapePoints out;
    each_shape(shapes, [&](int s) { add_points(out, points_of(shapes, s)); });
    return out;
}

std::vector<int> touched_shapes(const ShapePoints& points) {
    std::vector<int> out;
    for (const ShapePoint& p : points) {
        if (out.empty() || out.back() != p.shape) {
            out.push_back(p.shape);
        }
    }
    return out;
}

std::vector<int> whole_shapes(const LightShapes& shapes, const ShapePoints& points) {
    std::vector<int> out;
    for (const int s : touched_shapes(points)) {
        const auto n = static_cast<std::size_t>(
            std::count_if(points.begin(), points.end(), [&](const ShapePoint& p) { return p.shape == s; }));
        if (n == shape_size(shapes, s)) {
            out.push_back(s);
        }
    }
    return out;
}

void add_points(ShapePoints& points, const ShapePoints& more) {
    points.insert(points.end(), more.begin(), more.end());
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
}

void remove_points(ShapePoints& points, const ShapePoints& less) {
    std::erase_if(points, [&](const ShapePoint& p) { return has_point(less, p); });
}

void prune_points(const LightShapes& shapes, ShapePoints& points) {
    std::erase_if(points, [&](const ShapePoint& p) { return !shape_point(shapes, p); });
}

std::optional<Vec3> middle_of(const LightShapes& shapes, const ShapePoints& points) {
    Vec3 sum{};
    float n = 0;
    for (const ShapePoint& p : points) {
        if (const Vec3* v = shape_point(shapes, p)) {
            sum = sum + *v;
            n += 1;
        }
    }
    return n == 0 ? std::nullopt : std::optional<Vec3>(sum * (1 / n));
}

std::optional<Vec3> shape_normal(const LightShapes& shapes, int shape) {
    const std::size_t n = shape_size(shapes, shape);
    Vec3 sum{};
    if (n < 3) {
        return std::nullopt;
    }
    // Relative to a corner: far from the origin the products would lose the small differences.
    const Vec3 origin = *shape_point(shapes, point_at(shape, 0));
    for (std::size_t k = 0; k < n; ++k) {
        sum = sum + cross(*shape_point(shapes, point_at(shape, k)) - origin,
                          *shape_point(shapes, point_at(shape, next_of(k, n))) - origin);
    }
    const float l = length(sum);
    return l < 1e-4f ? std::nullopt : std::optional<Vec3>(sum * (1 / l));
}

namespace {

// Two directions on the plane facing `n`: level, and up it.
std::pair<Vec3, Vec3> plane_axes(Vec3 n) {
    const Vec3 level = cross(Vec3{0, 0, 1}, n);
    const Vec3 u = length(level) < 0.05f ? render::normalize(Vec3{1, 0, 0} - n * n.x) : render::normalize(level);
    return {u, cross(n, u)};
}

} // namespace

Mat3 shape_axes(const LightShapes& shapes, int shape) {
    Mat3 out;
    const auto n = shape_normal(shapes, shape);
    if (!n) {
        return out;
    }
    const auto [u, v] = plane_axes(*n);
    const std::array<Vec3, 3> columns{u, v, *n};
    for (std::size_t c = 0; c < 3; ++c) {
        out.m[0][c] = columns[c].x;
        out.m[1][c] = columns[c].y;
        out.m[2][c] = columns[c].z;
    }
    return out;
}

void move_points(LightShapes& shapes, const ShapePoints& points, const std::function<Vec3(Vec3)>& to) {
    for (const ShapePoint& p : points) {
        if (Vec3* v = shape_point(shapes, p)) {
            *v = to(*v);
        }
    }
}

void delete_points(LightShapes& shapes, const ShapePoints& points, bool* glow_kept) {
    if (glow_kept) {
        *glow_kept = false;
    }
    const std::vector<int> touched = touched_shapes(points);
    for (auto s = touched.rbegin(); s != touched.rend(); ++s) { // from the end: places stay right
        const auto count = static_cast<std::size_t>(
            std::count_if(points.begin(), points.end(), [&](const ShapePoint& p) { return p.shape == *s; }));
        if (*s == kGlowShape) {
            if (count == shape_size(shapes, *s)) {
                shapes.glow.reset();
            } else if (glow_kept) {
                *glow_kept = shapes.glow.has_value();
            }
            continue;
        }
        if (!is_polygon(shapes, *s)) {
            continue;
        }
        std::vector<Vec3>& corners = shapes.polygons[static_cast<std::size_t>(*s)].points;
        if (corners.size() < count + 3) {
            shapes.polygons.erase(shapes.polygons.begin() + *s);
            continue;
        }
        for (std::size_t k = corners.size(); k-- > 0;) {
            if (has_point(points, point_at(*s, k))) {
                corners.erase(corners.begin() + static_cast<std::ptrdiff_t>(k));
            }
        }
    }
}

std::optional<ShapePoint> insert_point(LightShapes& shapes, ShapePoint edge, Vec3 at) {
    if (!is_polygon(shapes, edge.shape) || !shape_point(shapes, edge)) {
        return std::nullopt;
    }
    std::vector<Vec3>& corners = shapes.polygons[static_cast<std::size_t>(edge.shape)].points;
    if (corners.size() >= model::kMaxPolygonPoints) {
        return std::nullopt;
    }
    corners.insert(corners.begin() + edge.point + 1, at);
    return ShapePoint{edge.shape, edge.point + 1};
}

ShapePoints subdivide(LightShapes& shapes, const ShapePoints& points) {
    ShapePoints out;
    for (const int s : touched_shapes(points)) {
        if (!is_polygon(shapes, s)) {
            for (const ShapePoint& p : points) {
                if (p.shape == s) {
                    out.push_back(p);
                }
            }
            continue;
        }
        std::vector<Vec3>& corners = shapes.polygons[static_cast<std::size_t>(s)].points;
        const std::size_t n = corners.size();
        std::size_t room = model::kMaxPolygonPoints > n ? model::kMaxPolygonPoints - n : 0;
        std::vector<Vec3> next;
        for (std::size_t k = 0; k < n; ++k) {
            const bool on = has_point(points, point_at(s, k));
            if (on) {
                out.push_back(point_at(s, next.size()));
            }
            next.push_back(corners[k]);
            if (on && room > 0 && has_point(points, point_at(s, next_of(k, n)))) {
                out.push_back(point_at(s, next.size()));
                next.push_back((corners[k] + corners[next_of(k, n)]) * 0.5f);
                --room;
            }
        }
        corners = std::move(next);
    }
    std::sort(out.begin(), out.end());
    return out;
}

ShapePoints extrude(LightShapes& shapes, const ShapePoints& points) {
    ShapePoints out;
    for (const int s : touched_shapes(points)) {
        if (!is_polygon(shapes, s)) {
            continue;
        }
        std::vector<Vec3>& corners = shapes.polygons[static_cast<std::size_t>(s)].points;
        const std::size_t n = corners.size();
        const auto on = [&](std::size_t k) { return has_point(points, point_at(s, k % n)); };
        // Start where a run does not wrap around the end of the list.
        std::size_t start = 0;
        while (start < n && on(start)) {
            ++start;
        }
        if (start == n) {
            continue; // whole
        }
        std::rotate(corners.begin(), corners.begin() + static_cast<std::ptrdiff_t>(start), corners.end());
        std::vector<Vec3> next;
        ShapePoints made;
        for (std::size_t k = 0; k < n;) {
            if (!on(k + start)) {
                next.push_back(corners[k++]);
                continue;
            }
            std::size_t end = k;
            while (end < n && on(end + start)) {
                ++end;
            }
            // a b -> a a' b' b: the old run's ends stay as the feet of the new one. A single corner
            // gets one copy beside it.
            next.push_back(corners[k]);
            for (std::size_t j = k; j < end; ++j) {
                made.push_back(point_at(s, next.size()));
                next.push_back(corners[j]);
            }
            if (end - k > 1) {
                next.push_back(corners[end - 1]);
            }
            k = end;
        }
        if (next.size() > model::kMaxPolygonPoints) { // as it was
            std::rotate(corners.begin(), corners.end() - static_cast<std::ptrdiff_t>(start), corners.end());
            continue;
        }
        corners = std::move(next);
        out.insert(out.end(), made.begin(), made.end());
    }
    return out;
}

std::vector<model::LitPolygon> copy_polygons(const LightShapes& shapes, const ShapePoints& points) {
    std::vector<model::LitPolygon> out;
    for (const int s : touched_shapes(points)) {
        if (!is_polygon(shapes, s)) {
            continue;
        }
        model::LitPolygon copy = shapes.polygons[static_cast<std::size_t>(s)];
        copy.points.clear();
        for (const ShapePoint& p : points) {
            if (p.shape == s && shape_point(shapes, p)) {
                copy.points.push_back(*shape_point(shapes, p));
            }
        }
        if (copy.points.size() >= 3) {
            out.push_back(std::move(copy));
        }
    }
    return out;
}

ShapePoints paste_polygons(LightShapes& shapes, const std::vector<model::LitPolygon>& polygons) {
    ShapePoints out;
    for (const model::LitPolygon& p : polygons) {
        if (shapes.polygons.size() >= model::kMaxSetupPolygons || p.points.size() < 3) {
            continue;
        }
        shapes.polygons.push_back(p);
        add_points(out, points_of(shapes, static_cast<int>(shapes.polygons.size()) - 1));
    }
    return out;
}

std::vector<model::LitPolygon> mirrored(std::vector<model::LitPolygon> polygons) {
    for (model::LitPolygon& p : polygons) {
        for (Vec3& v : p.points) {
            v.y = -v.y;
        }
        std::reverse(p.points.begin(), p.points.end());
    }
    return polygons;
}

void flatten(LightShapes& shapes, const ShapePoints& points) {
    for (const int s : touched_shapes(points)) {
        const auto n = shape_normal(shapes, s);
        const ShapePoints whole = points_of(shapes, s);
        const auto middle = middle_of(shapes, whole);
        if (n && middle) {
            move_points(shapes, whole, [&](Vec3 v) { return v - *n * dot(v - *middle, *n); });
        }
    }
}

std::vector<Vec3> plane_rectangle(Vec3 from, Vec3 to, Vec3 normal) {
    const auto [u, v] = plane_axes(render::normalize(normal));
    const float along = dot(to - from, u), up = dot(to - from, v);
    if (std::abs(along) < 0.5f || std::abs(up) < 0.5f) {
        return {};
    }
    std::vector<Vec3> out{from, from + u * along, from + u * along + v * up, from + v * up};
    if (along * up < 0) { // counter-clockwise seen from where it faces
        std::reverse(out.begin(), out.end());
    }
    return out;
}

ShapePoints ShapeHit::points(const LightShapes& shapes) const {
    switch (kind) {
    case Kind::Point:
        return {{shape, point}};
    case Kind::Edge: {
        ShapePoints both{{shape, point}};
        add_points(both, {point_at(shape, next_of(static_cast<std::size_t>(point), shape_size(shapes, shape)))});
        return both;
    }
    case Kind::Face:
        break;
    }
    return points_of(shapes, shape);
}

std::optional<ShapeHit> pick_shape(const PickView& view, const LightShapes& shapes, Vec2 pointer, float reach) {
    std::optional<ShapeHit> found;
    float best = reach;
    const auto distance = [&](Vec2 p) { return std::hypot(p.x - pointer.x, p.y - pointer.y); };
    each_shape(shapes, [&](int s) {
        for (const ShapePoint& p : points_of(shapes, s)) {
            const Vec3 at = *shape_point(shapes, p);
            if (const auto on = project(view, at); on && distance(*on) < best) {
                best = distance(*on);
                found = ShapeHit{ShapeHit::Kind::Point, s, p.point, at};
            }
        }
    });
    if (found) {
        return found;
    }
    best = reach * 0.6f; // a corner is easier to miss than an edge
    each_shape(shapes, [&](int s) {
        const std::size_t n = shape_size(shapes, s);
        for (std::size_t k = 0; k < n; ++k) {
            const Vec3 a = *shape_point(shapes, point_at(s, k)), b = *shape_point(shapes, point_at(s, next_of(k, n)));
            const auto p = project(view, a), q = project(view, b);
            if (!p || !q) {
                continue;
            }
            const Vec2 d{q->x - p->x, q->y - p->y};
            const float l2 = d.x * d.x + d.y * d.y;
            const float t = l2 < 1e-6f ? 0.0f
                                       : std::clamp(((pointer.x - p->x) * d.x + (pointer.y - p->y) * d.y) / l2,
                                                    0.0f, 1.0f);
            if (const float away = distance({p->x + d.x * t, p->y + d.y * t}); away < best) {
                best = away;
                found = ShapeHit{ShapeHit::Kind::Edge, s, static_cast<int>(k), a + (b - a) * t};
            }
        }
    });
    if (found) {
        return found;
    }
    // Inside: the smallest, so that a polygon on the glow can be reached.
    best = std::numeric_limits<float>::max();
    each_shape(shapes, [&](int s) {
        std::vector<Vec2> outline;
        for (const ShapePoint& p : points_of(shapes, s)) {
            const auto on = project(view, *shape_point(shapes, p));
            if (!on) {
                return;
            }
            outline.push_back(*on);
        }
        bool inside = false;
        float area = 0;
        for (std::size_t k = 0; k < outline.size(); ++k) {
            const Vec2 a = outline[k], b = outline[next_of(k, outline.size())];
            area += a.x * b.y - b.x * a.y;
            if ((a.y > pointer.y) != (b.y > pointer.y) &&
                pointer.x < (b.x - a.x) * (pointer.y - a.y) / (b.y - a.y) + a.x) {
                inside = !inside;
            }
        }
        if (inside && std::abs(area) < best) {
            best = std::abs(area);
            found = ShapeHit{ShapeHit::Kind::Face, s, 0, {}};
        }
    });
    return found;
}

ShapePoints points_in_box(const PickView& view, const LightShapes& shapes, Vec2 a, Vec2 b) {
    ShapePoints out;
    for (const ShapePoint& p : all_points(shapes)) {
        const auto on = project(view, *shape_point(shapes, p));
        if (on && on->x >= std::min(a.x, b.x) && on->x <= std::max(a.x, b.x) && on->y >= std::min(a.y, b.y) &&
            on->y <= std::max(a.y, b.y)) {
            out.push_back(p);
        }
    }
    return out;
}

} // namespace oe::editor
