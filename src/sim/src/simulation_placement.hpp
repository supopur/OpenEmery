#pragma once

#include "oe/sim/simulation.hpp"

namespace oe::sim::detail {

// Leave door approaches clear without erasing narrow buildings.
inline float house_extent(float half) {
    return half - std::min(40.f, half * .25f);
}

inline ObjectKind kind_of(model::MapObjectKind k) {
    switch (k) {
    case model::MapObjectKind::House: return ObjectKind::House;
    case model::MapObjectKind::OpenHouse: return ObjectKind::OpenHouse;
    case model::MapObjectKind::Vehicle: return ObjectKind::Vehicle;
    case model::MapObjectKind::Person: return ObjectKind::Person;
    case model::MapObjectKind::Object: break;
    }
    return ObjectKind::Object;
}

// Footprint of a vehicle from its world bounds and heading: the box whose rotated
// outline fits the bounds. Near 45 degrees the two are not separable; then nullopt.
inline std::optional<std::pair<float, float>> footprint(const Aabb& b, float heading) {
    const float ex = (b.max.x - b.min.x) * 0.5f, ey = (b.max.y - b.min.y) * 0.5f;
    const float c = std::abs(std::cos(heading)), s = std::abs(std::sin(heading));
    const float det = c * c - s * s;
    if (std::abs(det) < 0.3f || ex <= 0 || ey <= 0) {
        return std::nullopt;
    }
    const float half_l = (c * ex - s * ey) / det, half_w = (c * ey - s * ex) / det;
    if (half_l <= 0 || half_w <= 0) {
        return std::nullopt;
    }
    return std::pair{half_l * 2, half_w * 2};
}

inline void assign_radii(World::ObjectSpec& spec, const Aabb* bounds, const MoverParams* params) {
    if (bounds) {
        const float dx = bounds->max.x - bounds->min.x;
        const float dy = bounds->max.y - bounds->min.y;
        const float dz = bounds->max.z - bounds->min.z;
        if (dx >= 0 && dy >= 0 && dz >= 0 && (dx > 0 || dy > 0 || dz > 0)) {
            spec.radius = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
            spec.radius_xy = 0.5f * std::hypot(dx, dy);
            return;
        }
    }
    if (spec.kind == ObjectKind::Vehicle && params) {
        spec.radius_xy = 0.5f * std::hypot(params->length, params->width);
        spec.radius = spec.radius_xy;
    } else if (spec.kind == ObjectKind::Person) {
        spec.radius = 20.0f;
        spec.radius_xy = 20.0f;
    }
}

inline Vec3 rotate(const Mat3& r, Vec3 v) {
    return {r.m[0][0] * v.x + r.m[0][1] * v.y + r.m[0][2] * v.z, r.m[1][0] * v.x + r.m[1][1] * v.y + r.m[1][2] * v.z,
            r.m[2][0] * v.x + r.m[2][1] * v.y + r.m[2][2] * v.z};
}

inline Vec3 unrotate(const Mat3& r, Vec3 v) {
    return {r.m[0][0] * v.x + r.m[1][0] * v.y + r.m[2][0] * v.z,
            r.m[0][1] * v.x + r.m[1][1] * v.y + r.m[2][1] * v.z,
            r.m[0][2] * v.x + r.m[1][2] * v.y + r.m[2][2] * v.z};
}

inline constexpr std::uint32_t kBlockedPerson = 1u << 31;

// Only the fallback grid needs walls widened to span coarse cell centres.
inline void update_walk_grid(NavGrid& grid, NavMesh::WalkRect r, bool add) {
    if (std::max(r.half_length, r.half_width) >= 100) {
        r.half_length = std::max(r.half_length, 40.f);
        r.half_width = std::max(r.half_width, 40.f);
    }
    if (add) {
        grid.add_obstacle({r.x, r.y, 0}, r.half_length, r.half_width, r.heading);
    } else {
        grid.remove_obstacle({r.x, r.y, 0}, r.half_length, r.half_width, r.heading);
    }
}

} // namespace oe::sim::detail
