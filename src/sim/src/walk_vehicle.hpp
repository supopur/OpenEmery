// Vehicle geometry shared by pedestrian steering, collision response and path tracing.
#pragma once

#include "oe/sim/world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace oe::sim::detail {

inline constexpr float kWalkRadius = 18;
inline constexpr float kWalkBlock = 12; // inscribed in the rounded clearance at a vehicle corner
inline constexpr float kWalkCorner = 22;
inline constexpr float kWalkGiveUp = 20; // seconds blocked before failing the action

struct WalkBox {
    ObjectId id;
    float c = 1, s = 0, hl = 0, hw = 0;
    Vec3 centre;
    bool ground = false;
    WalkBox() = default;
    WalkBox(Vec3 at, const Mover& vehicle)
        : id(vehicle.id), c(std::cos(vehicle.heading)), s(std::sin(vehicle.heading)),
          hl(vehicle.params.length * 0.5f), hw(vehicle.params.width * 0.5f),
          centre{at.x + vehicle.params.center_x * c - vehicle.params.center_y * s,
                 at.y + vehicle.params.center_x * s + vehicle.params.center_y * c, at.z},
          ground(vehicle.ground_vehicle()) {}

    Vec3 local(Vec3 q) const {
        return {(q.x - centre.x) * c + (q.y - centre.y) * s, -(q.x - centre.x) * s + (q.y - centre.y) * c, 0};
    }
    float outside(Vec3 q) const {
        const Vec3 l = local(q);
        return std::max(std::abs(l.x) - hl, std::abs(l.y) - hw);
    }
    bool allows_entry(const Mover& m) const {
        // Water rescue and aircraft boarding can target the craft itself. A ground
        // vehicle never stops being solid just because it covers the destination.
        return !ground && !m.route.empty() && outside(m.route.back().position) < kWalkBlock;
    }

    // Let a walker already overlapped by a moving vehicle get out.
    std::optional<Vec3> push_out(Vec3 from, Vec3 next, const Mover& m) const {
        if (outside(from) < 0 || allows_entry(m)) {
            return std::nullopt;
        }
        Vec3 q = local(next);
        const float cx = std::clamp(q.x, -hl, hl), cy = std::clamp(q.y, -hw, hw);
        const float dx = q.x - cx, dy = q.y - cy;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d >= kWalkRadius) {
            // A long step can clear a thin body entirely between updates.
            if (ground && blocks(from, next, 0)) return from;
            return std::nullopt;
        }
        if (d > 0.01f) {
            q = {cx + dx / d * kWalkRadius, cy + dy / d * kWalkRadius, 0};
        } else if (hl - std::abs(q.x) < hw - std::abs(q.y)) {
            q.x = std::copysign(hl + kWalkRadius, q.x);
        } else {
            q.y = std::copysign(hw + kWalkRadius, q.y);
        }
        const Vec3 out{centre.x + q.x * c - q.y * s, centre.y + q.x * s + q.y * c, next.z};
        return ground && blocks(from, out, 0) ? from : out;
    }

    // Whether the straight way from p to q goes through the box grown by `margin`.
    bool blocks(Vec3 p, Vec3 q, float margin) const {
        const Vec3 a = local(p), b = local(q);
        if (std::min(a.x, b.x) >= hl + margin || std::max(a.x, b.x) <= -hl - margin ||
            std::min(a.y, b.y) >= hw + margin || std::max(a.y, b.y) <= -hw - margin) return false;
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
