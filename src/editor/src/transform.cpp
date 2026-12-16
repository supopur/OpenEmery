#include "oe/editor/transform.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace oe::editor {
namespace {

constexpr float kDegrees = std::numbers::pi_v<float> / 180;

float& component(Vec3& v, int axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}
float component(const Vec3& v, int axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}

} // namespace

Mat3 multiply(const Mat3& a, const Mat3& b) {
    Mat3 out;
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            out.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c];
        }
    }
    return out;
}

Vec3 multiply(const Mat3& a, Vec3 v) {
    return {a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z,
            a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z,
            a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z};
}

Mat3 rotation_about(Vec3 axis, float radians) {
    const Vec3 a = render::normalize(axis);
    const float c = std::cos(radians), s = std::sin(radians), t = 1 - c;
    Mat3 out;
    out.m = {{{t * a.x * a.x + c, t * a.x * a.y - s * a.z, t * a.x * a.z + s * a.y},
              {t * a.x * a.y + s * a.z, t * a.y * a.y + c, t * a.y * a.z - s * a.x},
              {t * a.x * a.z - s * a.y, t * a.y * a.z + s * a.x, t * a.z * a.z + c}}};
    return out;
}

Vec3 object_axis(const Mat3& r, int axis) {
    const auto c = static_cast<std::size_t>(std::clamp(axis, 0, 2));
    const Vec3 v = render::normalize({r.m[0][c], r.m[1][c], r.m[2][c]});
    return v == Vec3{} ? Vec3{axis == 0 ? 1.0f : 0, axis == 1 ? 1.0f : 0, axis == 2 ? 1.0f : 0} : v;
}

Mat4 object_matrix(const Placement& p) {
    Mat4 out = render::affine(p.rotation, p.position);
    const float scale[3] = {p.scale.x, p.scale.y, p.scale.z};
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            out.m[r][c] *= scale[c];
        }
    }
    return out;
}

Vec3 euler_degrees(const Mat3& r) {
    // r = Rz(heading) * Ry(tilt) * Rx(roll)
    const float sine = std::clamp(-r.m[2][0], -1.0f, 1.0f);
    const float tilt = std::asin(sine);
    float roll, heading;
    if (std::abs(sine) < 0.99999f) {
        roll = std::atan2(r.m[2][1], r.m[2][2]);
        heading = std::atan2(r.m[1][0], r.m[0][0]);
    } else { // looking straight up or down: only the sum is fixed, so all of it is heading
        roll = 0;
        heading = std::atan2(-r.m[0][1], r.m[1][1]);
    }
    return {roll / kDegrees, tilt / kDegrees, heading / kDegrees};
}

Mat3 from_euler_degrees(Vec3 d) {
    return multiply(
        rotation_about({0, 0, 1}, d.z * kDegrees),
        multiply(rotation_about({0, 1, 0}, d.y * kDegrees), rotation_about({1, 0, 0}, d.x * kDegrees)));
}

Aabb moved_box(const Aabb& b, const Mat4& by) {
    Aabb out{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (int i = 0; i < 8; ++i) {
        const Vec3 p = render::transform_point(
            by, {(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z});
        out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y), std::min(out.min.z, p.z)};
        out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y), std::max(out.max.z, p.z)};
    }
    return out;
}

Placement moved(const Placement& from, const Motion& motion, Vec3 pivot, const Aabb* local) {
    Placement to = from;
    if (motion.none()) {
        return to;
    }
    using render::operator+;
    using render::operator-;
    const Vec3 offset = from.position - pivot;
    const bool turns = motion.angle != 0;
    const Mat3 turn = turns ? rotation_about(motion.axis, motion.angle) : Mat3{};
    const bool scales = !(motion.factors == Vec3{1, 1, 1});
    Vec3 away = offset;
    if (scales) {
        to.scale = {from.scale.x * motion.factors.x, from.scale.y * motion.factors.y,
                    from.scale.z * motion.factors.z};
        // Where it stands relative to the pivot grows with it, by the factors along the world axes
        // (all the same when several are scaled: the editor scales them evenly).
        away = {away.x * motion.factors.x, away.y * motion.factors.y, away.z * motion.factors.z};
    }
    if (turns) {
        to.rotation = multiply(turn, from.rotation);
        away = multiply(turn, away);
    }
    // Kept exactly where it was when the pivot is its own position.
    to.position = (offset == Vec3{} ? from.position : pivot + away) + motion.move;

    if (!turns && !scales) {
        to.bounds = {from.bounds.min + (to.position - from.position),
                     from.bounds.max + (to.position - from.position)};
    } else if (local) {
        to.bounds = moved_box(*local, object_matrix(to));
    } else {
        Mat4 by = render::affine(turn, {0, 0, 0});
        const Aabb centred{from.bounds.min - from.position, from.bounds.max - from.position};
        const Aabb scaled{{centred.min.x * motion.factors.x, centred.min.y * motion.factors.y,
                           centred.min.z * motion.factors.z},
                          {centred.max.x * motion.factors.x, centred.max.y * motion.factors.y,
                           centred.max.z * motion.factors.z}};
        const Aabb turned = moved_box(scaled, by);
        to.bounds = {turned.min + to.position, turned.max + to.position};
    }
    return to;
}

float snap(float value, float step) {
    return step > 0 ? std::round(value / step) * step : value;
}

Vec3 snap(Vec3 v, float step) {
    return {snap(v.x, step), snap(v.y, step), snap(v.z, step)};
}

std::vector<Vec3> align_offsets(std::span<const Aabb> boxes, int axis, Align how, const Aabb& to) {
    const auto at = [axis, how](const Aabb& b) {
        const float low = component(b.min, axis), high = component(b.max, axis);
        return how == Align::Min ? low : how == Align::Max ? high : (low + high) / 2;
    };
    std::vector<Vec3> out(boxes.size());
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        component(out[i], axis) = at(to) - at(boxes[i]);
    }
    return out;
}

std::vector<Vec3> distribute_offsets(std::span<const Aabb> boxes, int axis, bool by_gaps) {
    std::vector<Vec3> out(boxes.size());
    if (boxes.size() < 3) {
        return out;
    }
    const auto middle = [&](std::size_t i) {
        return (component(boxes[i].min, axis) + component(boxes[i].max, axis)) / 2;
    };
    const auto size = [&](std::size_t i) {
        return component(boxes[i].max, axis) - component(boxes[i].min, axis);
    };
    std::vector<std::size_t> order(boxes.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return middle(a) < middle(b); });
    const std::size_t n = order.size(), first = order.front(), last = order.back();
    if (by_gaps) {
        float taken = 0;
        for (const std::size_t i : order) {
            taken += size(i);
        }
        const float span = component(boxes[last].max, axis) - component(boxes[first].min, axis);
        const float gap = (span - taken) / static_cast<float>(n - 1);
        float edge = component(boxes[first].max, axis) + gap;
        for (std::size_t k = 1; k + 1 < n; ++k) {
            const std::size_t i = order[k];
            component(out[i], axis) = edge - component(boxes[i].min, axis);
            edge += size(i) + gap;
        }
    } else {
        const float step = (middle(last) - middle(first)) / static_cast<float>(n - 1);
        for (std::size_t k = 1; k + 1 < n; ++k) {
            const std::size_t i = order[k];
            component(out[i], axis) = middle(first) + step * static_cast<float>(k) - middle(i);
        }
    }
    return out;
}

} // namespace oe::editor
