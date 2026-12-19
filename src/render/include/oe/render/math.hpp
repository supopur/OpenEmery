#pragma once
// Vector and matrix operations for rendering, on the value types of oe/core/math.hpp.
//
// Conventions as there: right-handed, Z up, row-major matrices acting on column
// vectors (p' = M * p), translation in the last column.

#include "oe/core/math.hpp"

#include <cmath>

namespace oe::render {

inline Vec3 operator+(Vec3 a, Vec3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Vec3 operator-(Vec3 a, Vec3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Vec3 operator*(Vec3 a, float s) {
    return {a.x * s, a.y * s, a.z * s};
}
inline Vec3 operator*(float s, Vec3 a) {
    return a * s;
}
inline float dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length(Vec3 a) {
    return std::sqrt(dot(a, a));
}
inline Vec3 normalize(Vec3 a) {
    const float l = length(a);
    return l > 0 ? a * (1.0f / l) : Vec3{};
}

Mat4 operator*(const Mat4& a, const Mat4& b);

// The point p transformed by m (w = 1).
Vec3 transform_point(const Mat4& m, Vec3 p);
// The direction d transformed by the upper 3x3 of m (w = 0).
Vec3 transform_direction(const Mat4& m, Vec3 d);

Mat4 transpose(const Mat4& m);
// Inverse of a matrix whose upper 3x3 is a rotation (orthonormal) and whose last row is 0 0 0 1.
Mat4 inverse_rigid(const Mat4& m);

Mat4 translation(Vec3 t);
// Rotation part from a Mat3, translation from t.
Mat4 affine(const Mat3& rotation, Vec3 t);
// Scale along local axes, rotate, then translate.
inline Mat4 scaled_affine(const Mat3& rotation, Vec3 position, Vec3 factors) {
    Mat4 out = affine(rotation, position);
    const float scale[3] = {factors.x, factors.y, factors.z};
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            out.m[r][c] *= scale[c];
        }
    }
    return out;
}

// View matrix of a camera at `eye` looking at `target`; the camera looks along its -Z.
Mat4 look_at(Vec3 eye, Vec3 target, Vec3 up);

// Perspective projection with reversed depth and no far plane: view-space depth
// `near` maps to depth 1, infinity to depth 0. Clip space as in Direct3D, Metal
// and SDL_GPU: x and y in -1..1 with y up, depth 0..1.
Mat4 perspective_reverse_z(float vertical_fov_radians, float aspect, float near_plane);

// Unit quaternion (x, y, z, w) for rotations.
struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
    bool operator==(const Quat&) const = default;
};

// The rotation of b, then of a.
Quat operator*(Quat a, Quat b);
Quat axis_angle(Vec3 axis, float radians); // counterclockwise seen from the axis' tip
Quat unit(Quat q);                         // of length 1
Vec3 rotate(Quat q, Vec3 v);

Quat quat_from_matrix(const Mat4& m); // from the upper 3x3, which must be a rotation
Quat slerp(Quat a, Quat b, float t);
// Rotation from q in the upper 3x3, translation t.
Mat4 matrix_from(Quat q, Vec3 t);

// Linear interpolation between two rigid transforms: rotation by slerp, translation by lerp.
Mat4 interpolate_rigid(const Mat4& a, const Mat4& b, float t);

} // namespace oe::render
