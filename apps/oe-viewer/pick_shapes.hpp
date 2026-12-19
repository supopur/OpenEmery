#pragma once
// Rays against collision shapes (oe/model/collision.hpp), for picking and its debug view.

#include "oe/model/collision.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>
#include <vector>

namespace oe::viewer {

// What a click on a vehicle is tested against: true, a box around each model part that is drawn;
// false, the prototype's collision shapes (much larger in some mods), as the original data gives.
inline constexpr bool kPickByModelBounds = true;
// With kPickByModelBounds: the widest a person's box gets from its middle, in world units.
inline constexpr float kPersonHalfWidth = 20;

inline Vec3 turned(const Mat3& m, Vec3 v) {
    return {m.m[0][0] * v.x + m.m[0][1] * v.y + m.m[0][2] * v.z,
            m.m[1][0] * v.x + m.m[1][1] * v.y + m.m[1][2] * v.z,
            m.m[2][0] * v.x + m.m[2][1] * v.y + m.m[2][2] * v.z};
}
inline Vec3 turned_back(const Mat3& m, Vec3 v) { // by the transpose
    return {m.m[0][0] * v.x + m.m[1][0] * v.y + m.m[2][0] * v.z,
            m.m[0][1] * v.x + m.m[1][1] * v.y + m.m[2][1] * v.z,
            m.m[0][2] * v.x + m.m[1][2] * v.y + m.m[2][2] * v.z};
}

// Where the ray (unit direction) first enters a shape of an object at `position` with `rotation`,
// if before `limit`; else `limit`. Spheres are exact, cylinders are taken as the box around them.
inline float ray_shapes(Vec3 origin, Vec3 direction, std::span<const model::CollisionShape> shapes,
                        Vec3 position, const Mat3& rotation, float limit) {
    const Vec3 o = turned_back(rotation, {origin.x - position.x, origin.y - position.y, origin.z - position.z});
    const Vec3 d = turned_back(rotation, direction);
    for (const model::CollisionShape& s : shapes) {
        const Vec3 rel{o.x - s.centre.x, o.y - s.centre.y, o.z - s.centre.z};
        if (s.type == model::CollisionShape::Type::Sphere) {
            const float along = -(rel.x * d.x + rel.y * d.y + rel.z * d.z);
            const float off = rel.x * rel.x + rel.y * rel.y + rel.z * rel.z - along * along;
            const float r2 = s.half.x * s.half.x;
            if (off <= r2) {
                const float t = along - std::sqrt(r2 - off);
                if (t > 0 && t < limit) {
                    limit = t;
                }
            }
            continue;
        }
        const Vec3 lo = turned_back(s.rotation, rel), ld = turned_back(s.rotation, d);
        const float from[3] = {lo.x, lo.y, lo.z}, way[3] = {ld.x, ld.y, ld.z},
                    half[3] = {s.half.x, s.half.y, s.half.z};
        float near = 0, far = limit;
        bool hit = true;
        for (int k = 0; k < 3 && hit; ++k) {
            if (std::abs(way[k]) < 1e-8f) {
                hit = std::abs(from[k]) <= half[k];
                continue;
            }
            float a = (-half[k] - from[k]) / way[k], b = (half[k] - from[k]) / way[k];
            if (a > b) {
                std::swap(a, b);
            }
            near = std::max(near, a);
            far = std::min(far, b);
            hit = near <= far;
        }
        if (hit && near < limit) {
            limit = near;
        }
    }
    return limit;
}

} // namespace oe::viewer
