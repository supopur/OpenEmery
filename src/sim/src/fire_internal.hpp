#pragma once

#include "oe/sim/fire.hpp"

#include <cmath>

namespace oe::sim {
namespace fire_detail {

inline char lower_char(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

inline Vec3 transform(const Mat3& r, Vec3 v, Vec3 t) {
    return {r.m[0][0] * v.x + r.m[0][1] * v.y + r.m[0][2] * v.z + t.x,
            r.m[1][0] * v.x + r.m[1][1] * v.y + r.m[1][2] * v.z + t.y,
            r.m[2][0] * v.x + r.m[2][1] * v.y + r.m[2][2] * v.z + t.z};
}

inline float distance3(Vec3 a, Vec3 b) {
    const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

} // namespace fire_detail

template <class Fn> void FireSystem::visit_fires(ObjectId id, Fn&& fn) const {
    const ObjectFire* o = object(id);
    if (!o) {
        return;
    }
    if (o->own) {
        if (const std::uint32_t i = index_of(o->own); i != kNone) {
            fn(i);
        }
    }
    for (const FireId c : o->children) {
        if (const std::uint32_t i = index_of(c); i != kNone) {
            fn(i);
        }
    }
}

template <class Fn> bool FireSystem::any_fire(ObjectId id, Fn&& fn) const {
    bool any = false;
    visit_fires(id, [&](std::uint32_t i) { any = any || fn(i); });
    return any;
}

} // namespace oe::sim
