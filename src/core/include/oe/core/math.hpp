#pragma once
// Plain math value types for data models. No operations beyond what models need;
// simulation and rendering will use a full math library on top of these.
//
// Conventions: right-handed, Z up (as in the original game's data), units are
// metres unless a field says otherwise. Matrices are row-major and act on column
// vectors: p' = M * p, translation in m[0][3], m[1][3], m[2][3].

#include <array>

namespace oe {

struct Vec2 {
    float x = 0, y = 0;
    bool operator==(const Vec2&) const = default;
};

struct Vec3 {
    float x = 0, y = 0, z = 0;
    bool operator==(const Vec3&) const = default;
};

struct Vec4 {
    float x = 0, y = 0, z = 0, w = 0;
    bool operator==(const Vec4&) const = default;
};

struct Mat3 {
    std::array<std::array<float, 3>, 3> m{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};

    bool operator==(const Mat3&) const = default;
    static Mat3 identity() { return {}; }
};

struct Mat4 {
    std::array<std::array<float, 4>, 4> m{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}};
    bool operator==(const Mat4&) const = default;
    static Mat4 identity() { return {}; }
};

// Axis-aligned bounding box.
struct Aabb {
    Vec3 min, max;
    bool operator==(const Aabb&) const = default;
};

} // namespace oe
