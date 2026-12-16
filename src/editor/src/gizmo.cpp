#include "oe/editor/gizmo.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::editor {
namespace {

using render::operator+;
using render::operator-;
using render::operator*;
using render::cross;
using render::dot;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kPlaneNear = 0.25f, kPlaneFar = 0.5f; // of the plane squares, in arrow lengths
constexpr float kScalePixels = 120;                   // dragged this far doubles, on the middle handle

Vec3 axis_of(const Gizmo& g, int axis) {
    return object_axis(g.axes, axis);
}

// The axis of a single-axis handle, or -1.
int single(Handle h) {
    return h == Handle::X ? 0 : h == Handle::Y ? 1 : h == Handle::Z ? 2 : -1;
}

// The axis a plane handle does not move along.
int normal_of(Handle h) {
    return h == Handle::XY ? 2 : h == Handle::YZ ? 0 : h == Handle::ZX ? 1 : -1;
}

float distance_to(Vec2 p, Vec2 a, Vec2 b) {
    const float x = b.x - a.x, y = b.y - a.y;
    const float length = x * x + y * y;
    const float t = length > 0 ? std::clamp(((p.x - a.x) * x + (p.y - a.y) * y) / length, 0.0f, 1.0f) : 0;
    const float dx = a.x + x * t - p.x, dy = a.y + y * t - p.y;
    return std::sqrt(dx * dx + dy * dy);
}

} // namespace

float gizmo_size(const PickView& view, Vec3 pivot, float pixels) {
    const float depth = -render::transform_point(view.view, pivot).z;
    const float focal = view.projection.m[1][1] * view.size.y / 2;
    return pixels * std::max(depth, 1.0f) / std::max(focal, 1.0f);
}

std::vector<HandleShape> gizmo_shapes(const Gizmo& g, Tool tool) {
    std::vector<HandleShape> out;
    if (tool == Tool::Select) {
        return out;
    }
    constexpr Handle kAxes[3] = {Handle::X, Handle::Y, Handle::Z};
    if (tool == Tool::Rotate) {
        constexpr int kSegments = 48;
        for (int a = 0; a < 3; ++a) {
            const Vec3 u = axis_of(g, (a + 1) % 3), v = axis_of(g, (a + 2) % 3);
            HandleShape ring{kAxes[a], {}, true};
            for (int i = 0; i < kSegments; ++i) {
                const float t = static_cast<float>(i) * 2 * kPi / kSegments;
                ring.points.push_back(g.pivot + (u * std::cos(t) + v * std::sin(t)) * g.size);
            }
            out.push_back(std::move(ring));
        }
        return out;
    }
    for (int a = 0; a < 3; ++a) {
        out.push_back({kAxes[a], {g.pivot, g.pivot + axis_of(g, a) * g.size}, false});
    }
    if (tool == Tool::Move) {
        constexpr Handle kPlanes[3] = {Handle::XY, Handle::YZ, Handle::ZX};
        for (int p = 0; p < 3; ++p) {
            const Vec3 u = axis_of(g, p) * g.size, v = axis_of(g, (p + 1) % 3) * g.size;
            out.push_back(
                {kPlanes[p],
                 {g.pivot + u * kPlaneNear + v * kPlaneNear, g.pivot + u * kPlaneFar + v * kPlaneNear,
                  g.pivot + u * kPlaneFar + v * kPlaneFar, g.pivot + u * kPlaneNear + v * kPlaneFar},
                 true});
        }
    } else {
        out.push_back({Handle::All, {g.pivot}, false});
    }
    return out;
}

Handle pick_handle(const PickView& view, const Gizmo& gizmo, Tool tool, Vec2 pointer, float reach) {
    Handle best = Handle::None;
    float nearest = reach;
    std::vector<std::pair<Vec2, Vec2>> segments;
    for (const HandleShape& shape : gizmo_shapes(gizmo, tool)) {
        screen_segments(view, shape.points, shape.closed, segments);
        float d = 1e30f;
        for (const auto& [a, b] : segments) {
            // The inner end of an arrow is shared by all three: it takes its far three quarters.
            const bool arrow = !shape.closed && shape.points.size() == 2;
            const Vec2 from = arrow ? Vec2{a.x + (b.x - a.x) / 4, a.y + (b.y - a.y) / 4} : a;
            d = std::min(d, distance_to(pointer, from, b));
        }
        if (normal_of(shape.handle) >= 0 && segments.size() == 4) { // anywhere inside the square
            bool in = false;
            for (const auto& [a, b] : segments) {
                if ((a.y > pointer.y) != (b.y > pointer.y) &&
                    pointer.x < a.x + (pointer.y - a.y) / (b.y - a.y) * (b.x - a.x)) {
                    in = !in;
                }
            }
            if (in) {
                d = std::min(d, reach / 2);
            }
        }
        if (d < nearest) {
            nearest = d;
            best = shape.handle;
        }
    }
    return best;
}

GizmoDrag::GizmoDrag(const PickView& view, const Gizmo& gizmo, Tool tool, Handle handle, Vec2 pointer)
    : gizmo_(gizmo), tool_(tool), handle_(handle), grabbed_(pointer) {
    if (const int a = single(handle); a >= 0) {
        start_along_ = along(view, pointer, axis_of(gizmo_, a)).value_or(0);
    }
    if (const int n = normal_of(handle); n >= 0) {
        start_point_ = on_plane(view, pointer, axis_of(gizmo_, n)).value_or(gizmo_.pivot);
    }
    start_angle_ = angle_of(view, pointer);
}

std::optional<float> GizmoDrag::along(const PickView& view, Vec2 pointer, Vec3 axis) const {
    // The point of the axis nearest to the pointer's ray.
    const Ray ray = view_ray(view, pointer);
    const Vec3 w = gizmo_.pivot - ray.origin;
    const float b = dot(axis, ray.direction);
    const float apart = 1 - b * b;
    if (apart < 1e-4f) { // looking along the axis
        return std::nullopt;
    }
    const float t = (b * dot(ray.direction, w) - dot(axis, w)) / apart;
    return std::isfinite(t) ? std::optional<float>(t) : std::nullopt;
}

std::optional<Vec3> GizmoDrag::on_plane(const PickView& view, Vec2 pointer, Vec3 normal) const {
    const Ray ray = view_ray(view, pointer);
    const float facing = dot(ray.direction, normal);
    if (std::abs(facing) < 0.02f) { // edge on: a pixel would be a mile
        return std::nullopt;
    }
    const float t = dot(gizmo_.pivot - ray.origin, normal) / facing;
    if (t <= 0 || !std::isfinite(t)) {
        return std::nullopt;
    }
    return ray.origin + ray.direction * t;
}

float GizmoDrag::angle_of(const PickView& view, Vec2 pointer) const {
    const auto centre = project(view, gizmo_.pivot);
    return centre ? std::atan2(centre->y - pointer.y, pointer.x - centre->x) : 0;
}

Motion GizmoDrag::motion(const PickView& view, Vec2 pointer, const Snapping& snapping) const {
    Motion out;
    if (tool_ == Tool::Move) {
        if (const int a = single(handle_); a >= 0) {
            const Vec3 axis = axis_of(gizmo_, a);
            if (const auto t = along(view, pointer, axis)) {
                float distance = *t - start_along_;
                if (snapping.move > 0) {
                    // Along a world axis the pivot's coordinate lands on the grid.
                    const bool world =
                        std::max({std::abs(axis.x), std::abs(axis.y), std::abs(axis.z)}) > 0.9999f;
                    const float from = dot(gizmo_.pivot, axis);
                    distance =
                        world ? snap(from + distance, snapping.move) - from : snap(distance, snapping.move);
                }
                out.move = axis * distance;
            }
        } else if (const int n = normal_of(handle_); n >= 0) {
            if (const auto point = on_plane(view, pointer, axis_of(gizmo_, n))) {
                const Vec3 delta = *point - start_point_;
                for (int k = 1; k <= 2; ++k) {
                    const Vec3 axis = axis_of(gizmo_, (n + k) % 3);
                    const bool world =
                        std::max({std::abs(axis.x), std::abs(axis.y), std::abs(axis.z)}) > 0.9999f;
                    float distance = dot(delta, axis);
                    if (snapping.move > 0) {
                        const float from = dot(gizmo_.pivot, axis);
                        distance = world ? snap(from + distance, snapping.move) - from
                                         : snap(distance, snapping.move);
                    }
                    out.move = out.move + axis * distance;
                }
            }
        }
    } else if (tool_ == Tool::Rotate) {
        const int a = single(handle_);
        if (a < 0) {
            return out;
        }
        out.axis = axis_of(gizmo_, a);
        float turn = angle_of(view, pointer) - start_angle_;
        while (turn > kPi) {
            turn -= 2 * kPi;
        }
        while (turn < -kPi) {
            turn += 2 * kPi;
        }
        // Counter-clockwise on the screen is a positive turn about an axis that points at the eye.
        const Vec3 eye = render::transform_point(render::inverse_rigid(view.view), {0, 0, 0});
        if (dot(out.axis, eye - gizmo_.pivot) < 0) {
            turn = -turn;
        }
        out.angle = snap(turn, snapping.angle);
    } else if (tool_ == Tool::Scale) {
        const auto clamped = [&](float f) {
            f = snap(f, snapping.scale);
            return std::clamp(f, std::max(0.01f, snapping.scale), 100.0f);
        };
        if (const int a = single(handle_); a >= 0) {
            if (const auto t = along(view, pointer, axis_of(gizmo_, a))) {
                // By how much the grabbed point got farther from the pivot, in arrow lengths.
                const float factor = clamped(1 + (*t - start_along_) / std::max(gizmo_.size, 1e-3f));
                (a == 0 ? out.factors.x : a == 1 ? out.factors.y : out.factors.z) = factor;
            }
        } else if (handle_ == Handle::All) {
            const float pixels = (pointer.x - grabbed_.x) - (pointer.y - grabbed_.y);
            const float factor = clamped(1 + pixels / kScalePixels);
            out.factors = {factor, factor, factor};
        }
    }
    return out;
}

} // namespace oe::editor
