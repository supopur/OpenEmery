#include "oe/editor/modal.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>

namespace oe::editor {
namespace {

using render::operator+;
using render::operator-;
using render::operator*;
using render::dot;
using render::length;
using render::normalize;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kShortest = 24; // pixels: a scale started closer to the pivot counts as from here

Vec3 eye_of(const PickView& view) {
    return render::transform_point(render::inverse_rigid(view.view), {0, 0, 0});
}

std::optional<Vec3> on_plane(const Ray& ray, Vec3 point, Vec3 normal) {
    const float facing = dot(ray.direction, normal);
    if (std::abs(facing) < 0.1f) {
        return std::nullopt; // seen edge on
    }
    return ray.origin + ray.direction * (dot(point - ray.origin, normal) / facing);
}

// How far along the line through `point` the ray passes closest; none when they are nearly parallel.
std::optional<float> along(const Ray& ray, Vec3 point, Vec3 axis) {
    const float b = dot(axis, ray.direction);
    const float denominator = 1 - b * b;
    if (denominator < 0.01f) {
        return std::nullopt;
    }
    const Vec3 from = point - ray.origin;
    return (b * dot(ray.direction, from) - dot(axis, from)) / denominator;
}

bool world_axis(Vec3 v) {
    return std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)}) > 0.9999f;
}

} // namespace

void ModalTransform::constrain(int axis, bool plane) {
    plane = plane && kind_ != ModalKind::Rotate;
    if (axis_ == axis && plane_ == plane) {
        axis_ = -1;
        plane_ = false;
        return;
    }
    axis_ = axis;
    plane_ = plane;
}

void ModalTransform::type(char c) {
    if (c == '-') {
        if (!text_.empty() && text_.front() == '-') {
            text_.erase(text_.begin());
        } else {
            text_.insert(text_.begin(), '-');
        }
        return;
    }
    if (c == ',') {
        c = '.';
    }
    if (text_.size() >= 12 || (c == '.' && text_.find('.') != std::string::npos) ||
        (c != '.' && (c < '0' || c > '9'))) {
        return;
    }
    text_ += c;
}

void ModalTransform::erase() {
    if (!text_.empty()) {
        text_.pop_back();
    }
}

std::optional<float> ModalTransform::typed() const {
    if (text_.find_first_of("0123456789") == std::string::npos) {
        return std::nullopt;
    }
    return std::strtof(text_.c_str(), nullptr);
}

Vec3 ModalTransform::axis_direction(int axis) const {
    return object_axis(axes_, axis);
}

bool ModalTransform::seen_from_above(const PickView& view) const {
    return std::abs(normalize(eye_of(view) - pivot_).z) > 0.25f; // more than 15 degrees
}

Vec3 ModalTransform::grab(const PickView& view, Vec2 pointer, float step) const {
    // What holds the move: the keys, or the ground of a map.
    const bool grounded = axis_ < 0 && ground_ && seen_from_above(view);
    const int held = grounded ? 2 : axis_;
    const bool plane = grounded || plane_;
    // The distance moved along `axis`; on a world axis the pivot lands on the grid.
    const auto snapped = [&](Vec3 axis, float distance) {
        if (step <= 0) {
            return distance;
        }
        const float from = dot(pivot_, axis);
        return world_axis(axis) ? snap(from + distance, step) - from : snap(distance, step);
    };
    if (const auto value = typed()) {
        const int a = held < 0 ? 0 : plane ? (held + 1) % 3 : held;
        return axis_direction(a) * (*value * units_per_metre_);
    }
    const Ray from = view_ray(view, start_), to = view_ray(view, pointer);
    if (held >= 0 && !plane) {
        const Vec3 axis = axis_direction(held);
        const auto a = along(from, pivot_, axis), b = along(to, pivot_, axis);
        return a && b ? axis * snapped(axis, *b - *a) : Vec3{};
    }
    const Vec3 towards_eye = normalize(eye_of(view) - pivot_);
    Vec3 normal = held >= 0 ? axis_direction(held) : towards_eye;
    auto a = on_plane(from, pivot_, normal), b = on_plane(to, pivot_, normal);
    if (!a || !b) { // the plane is seen edge on: move across the screen, then drop the axis
        a = on_plane(from, pivot_, towards_eye);
        b = on_plane(to, pivot_, towards_eye);
        if (!a || !b) {
            return {};
        }
    }
    Vec3 move = *b - *a;
    if (held >= 0) {
        move = move - normal * dot(move, normal);
    }
    if (step > 0) {
        Vec3 on_grid{};
        for (int k = 0; k < 3; ++k) {
            const Vec3 axis = axis_direction(k);
            if (held < 0 || k != held) {
                on_grid = on_grid + axis * snapped(axis, dot(move, axis));
            }
        }
        move = on_grid;
    }
    return move;
}

float ModalTransform::turn(const PickView& view, Vec2 pointer, Vec3 about) const {
    const auto center = project(view, pivot_);
    if (!center) {
        return 0;
    }
    const auto angle = [&](Vec2 p) { return std::atan2(-(p.y - center->y), p.x - center->x); };
    float by = angle(pointer) - angle(start_);
    while (by > kPi) {
        by -= 2 * kPi;
    }
    while (by < -kPi) {
        by += 2 * kPi;
    }
    // Counter-clockwise on the screen is a positive turn about an axis that points at the eye.
    return dot(about, eye_of(view) - pivot_) < 0 ? -by : by;
}

Motion ModalTransform::motion(const PickView& view, Vec2 pointer, const Snapping& snapping) const {
    Motion out;
    switch (kind_) {
    case ModalKind::Grab:
        out.move = grab(view, pointer, snapping.move);
        break;
    case ModalKind::Rotate: {
        out.axis = axis_ >= 0                         ? axis_direction(axis_)
                   : ground_ && seen_from_above(view) ? Vec3{0, 0, 1}
                                                      : normalize(eye_of(view) - pivot_);
        const auto value = typed();
        out.angle = value ? *value * kPi / 180 : snap(turn(view, pointer, out.axis), snapping.angle);
        break;
    }
    case ModalKind::Scale: {
        float factor = 1;
        if (const auto value = typed()) {
            factor = *value;
        } else if (const auto center = project(view, pivot_)) {
            const auto distance = [&](Vec2 p) { return std::hypot(p.x - center->x, p.y - center->y); };
            const float began = std::max(distance(start_), kShortest);
            factor = snap(1 + (distance(pointer) - distance(start_)) / began, snapping.scale);
        }
        factor = std::clamp(factor, std::max(0.01f, typed() ? 0.0f : snapping.scale), 100.0f);
        const auto of = [&](int k) { return axis_ < 0 || (k == axis_) != plane_ ? factor : 1.0f; };
        out.factors = {of(0), of(1), of(2)};
        break;
    }
    }
    return out;
}

std::string ModalTransform::status(const Motion& motion) const {
    static constexpr const char* kKinds[] = {"Grab", "Rotate", "Scale"};
    std::string out = kKinds[static_cast<int>(kind_)];
    if (axis_ >= 0) {
        static constexpr const char* kAxes[] = {" X", " Y", " Z"};
        static constexpr const char* kPlanes[] = {" YZ", " XZ", " XY"};
        out += plane_ ? kPlanes[axis_] : kAxes[axis_];
    }
    char value[64];
    switch (kind_) {
    case ModalKind::Grab:
        if (axis_ >= 0 && !plane_) {
            std::snprintf(value, sizeof value, ": %.2f m",
                          dot(motion.move, axis_direction(axis_)) / units_per_metre_);
        } else {
            std::snprintf(value, sizeof value, ": %.2f, %.2f, %.2f m", motion.move.x / units_per_metre_,
                          motion.move.y / units_per_metre_, motion.move.z / units_per_metre_);
        }
        break;
    case ModalKind::Rotate:
        std::snprintf(value, sizeof value, ": %.1f deg", motion.angle * 180 / kPi);
        break;
    case ModalKind::Scale:
        std::snprintf(value, sizeof value, ": %.2f x",
                      axis_ < 0    ? motion.factors.x
                      : plane_     ? (axis_ == 0 ? motion.factors.y : motion.factors.x)
                      : axis_ == 0 ? motion.factors.x
                      : axis_ == 1 ? motion.factors.y
                                   : motion.factors.z);
        break;
    }
    out += value;
    if (!text_.empty()) {
        out += "  [" + text_ + "]";
    }
    return out;
}

} // namespace oe::editor
