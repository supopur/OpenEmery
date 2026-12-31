// Vehicle geometry shared by pedestrian steering, collision response and path tracing.
#pragma once

#include "oe/sim/world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace oe::sim::detail {

inline constexpr float kWalkRadius = 18;
inline constexpr float kWalkGiveUp = 20; // seconds before passing through a vehicle

struct WalkBox {
    Vec3 centre;
    float c, s, hl, hw;
    WalkBox() = default;
    WalkBox(Vec3 at, const Mover& vehicle)
        : centre(at), c(std::cos(vehicle.heading)), s(std::sin(vehicle.heading)),
          hl(vehicle.params.length * 0.5f), hw(vehicle.params.width * 0.5f) {}

    Vec3 local(Vec3 q) const {
        return {(q.x - centre.x) * c + (q.y - centre.y) * s, -(q.x - centre.x) * s + (q.y - centre.y) * c, 0};
    }
    float outside(Vec3 q) const {
        const Vec3 l = local(q);
        return std::max(std::abs(l.x) - hl, std::abs(l.y) - hw);
    }
    bool is_destination(const Mover& m) const {
        return !m.route.empty() && outside(m.route.back().position) < kWalkRadius + 10;
    }

    // A walker slides around the rounded corners of the vehicle. An approach to
    // this vehicle (e.g. its door) and an escape from inside it are unrestricted.
    std::optional<Vec3> push_out(Vec3 from, Vec3 next, const Mover& m) const {
        if (outside(from) < 0 || is_destination(m)) {
            return std::nullopt;
        }
        Vec3 q = local(next);
        const float cx = std::clamp(q.x, -hl, hl), cy = std::clamp(q.y, -hw, hw);
        const float dx = q.x - cx, dy = q.y - cy;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d >= kWalkRadius) {
            return std::nullopt;
        }
        if (d > 0.01f) {
            q = {cx + dx / d * kWalkRadius, cy + dy / d * kWalkRadius, 0};
        } else if (hl - std::abs(q.x) < hw - std::abs(q.y)) {
            q.x = std::copysign(hl + kWalkRadius, q.x);
        } else {
            q.y = std::copysign(hw + kWalkRadius, q.y);
        }
        return Vec3{centre.x + q.x * c - q.y * s, centre.y + q.x * s + q.y * c, next.z};
    }

    // Whether the straight way from p to q goes through the box grown by `margin`.
    bool blocks(Vec3 p, Vec3 q, float margin) const {
        const Vec3 a = local(p), b = local(q);
        float t0 = 0, t1 = 1;
        for (const auto& [from, d, half] : {std::array<float, 3>{a.x, b.x - a.x, hl + margin},
                                            std::array<float, 3>{a.y, b.y - a.y, hw + margin}}) {
            if (std::abs(d) < 1e-4f) {
                if (std::abs(from) >= half) {
                    return false;
                }
                continue;
            }
            float u = (-half - from) / d, v = (half - from) / d;
            if (u > v) {
                std::swap(u, v);
            }
            t0 = std::max(t0, u);
            t1 = std::min(t1, v);
        }
        return t0 < t1 - 1e-3f;
    }
};

} // namespace oe::sim::detail
