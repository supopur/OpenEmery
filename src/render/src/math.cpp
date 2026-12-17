#include "oe/render/math.hpp"

namespace oe::render {

Mat4 operator*(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            float s = 0;
            for (int k = 0; k < 4; ++k) {
                s += a.m[i][k] * b.m[k][j];
            }
            r.m[i][j] = s;
        }
    }
    return r;
}

Vec3 transform_point(const Mat4& m, Vec3 p) {
    return {m.m[0][0] * p.x + m.m[0][1] * p.y + m.m[0][2] * p.z + m.m[0][3],
            m.m[1][0] * p.x + m.m[1][1] * p.y + m.m[1][2] * p.z + m.m[1][3],
            m.m[2][0] * p.x + m.m[2][1] * p.y + m.m[2][2] * p.z + m.m[2][3]};
}

Vec3 transform_direction(const Mat4& m, Vec3 d) {
    return {m.m[0][0] * d.x + m.m[0][1] * d.y + m.m[0][2] * d.z,
            m.m[1][0] * d.x + m.m[1][1] * d.y + m.m[1][2] * d.z,
            m.m[2][0] * d.x + m.m[2][1] * d.y + m.m[2][2] * d.z};
}

Mat4 transpose(const Mat4& m) {
    Mat4 r;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            r.m[i][j] = m.m[j][i];
        }
    }
    return r;
}

Mat4 inverse_rigid(const Mat4& m) {
    Mat4 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            r.m[i][j] = m.m[j][i];
        }
    }
    const Vec3 t{m.m[0][3], m.m[1][3], m.m[2][3]};
    const Vec3 it = transform_direction(r, t);
    r.m[0][3] = -it.x;
    r.m[1][3] = -it.y;
    r.m[2][3] = -it.z;
    return r;
}

Mat4 translation(Vec3 t) {
    Mat4 r;
    r.m[0][3] = t.x;
    r.m[1][3] = t.y;
    r.m[2][3] = t.z;
    return r;
}

Mat4 affine(const Mat3& rotation, Vec3 t) {
    Mat4 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            r.m[i][j] = rotation.m[i][j];
        }
    }
    r.m[0][3] = t.x;
    r.m[1][3] = t.y;
    r.m[2][3] = t.z;
    return r;
}

Mat4 look_at(Vec3 eye, Vec3 target, Vec3 up) {
    const Vec3 f = normalize(target - eye);
    Vec3 s = cross(f, up);
    if (length(s) < 1e-6f) {
        s = cross(f, Vec3{0, 1, 0}); // looking straight along `up`
    }
    s = normalize(s);
    const Vec3 u = cross(s, f);
    Mat4 r;
    r.m[0] = {s.x, s.y, s.z, -dot(s, eye)};
    r.m[1] = {u.x, u.y, u.z, -dot(u, eye)};
    r.m[2] = {-f.x, -f.y, -f.z, dot(f, eye)};
    r.m[3] = {0, 0, 0, 1};
    return r;
}

Mat4 perspective_reverse_z(float vertical_fov_radians, float aspect, float near_plane) {
    const float f = 1.0f / std::tan(vertical_fov_radians / 2);
    Mat4 r;
    r.m[0] = {f / aspect, 0, 0, 0};
    r.m[1] = {0, f, 0, 0};
    r.m[2] = {0, 0, 0, near_plane};
    r.m[3] = {0, 0, -1, 0};
    return r;
}

Quat operator*(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Quat axis_angle(Vec3 axis, float radians) {
    const float l = length(axis);
    if (l <= 0) {
        return {};
    }
    const float s = std::sin(radians / 2) / l;
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(radians / 2)};
}

Quat unit(Quat q) {
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 0 ? Quat{q.x / l, q.y / l, q.z / l, q.w / l} : Quat{};
}

Vec3 rotate(Quat q, Vec3 v) {
    // v + 2 w (u x v) + 2 u x (u x v), with u the vector part.
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}

Quat quat_from_matrix(const Mat4& m) {
    const auto& a = m.m;
    const float trace = a[0][0] + a[1][1] + a[2][2];
    Quat q;
    if (trace > 0) {
        const float s = std::sqrt(trace + 1.0f) * 2;
        q.w = 0.25f * s;
        q.x = (a[2][1] - a[1][2]) / s;
        q.y = (a[0][2] - a[2][0]) / s;
        q.z = (a[1][0] - a[0][1]) / s;
    } else if (a[0][0] > a[1][1] && a[0][0] > a[2][2]) {
        const float s = std::sqrt(1.0f + a[0][0] - a[1][1] - a[2][2]) * 2;
        q.w = (a[2][1] - a[1][2]) / s;
        q.x = 0.25f * s;
        q.y = (a[0][1] + a[1][0]) / s;
        q.z = (a[0][2] + a[2][0]) / s;
    } else if (a[1][1] > a[2][2]) {
        const float s = std::sqrt(1.0f + a[1][1] - a[0][0] - a[2][2]) * 2;
        q.w = (a[0][2] - a[2][0]) / s;
        q.x = (a[0][1] + a[1][0]) / s;
        q.y = 0.25f * s;
        q.z = (a[1][2] + a[2][1]) / s;
    } else {
        const float s = std::sqrt(1.0f + a[2][2] - a[0][0] - a[1][1]) * 2;
        q.w = (a[1][0] - a[0][1]) / s;
        q.x = (a[0][2] + a[2][0]) / s;
        q.y = (a[1][2] + a[2][1]) / s;
        q.z = 0.25f * s;
    }
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 0 ? Quat{q.x / l, q.y / l, q.z / l, q.w / l} : Quat{};
}

Quat slerp(Quat a, Quat b, float t) {
    float c = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (c < 0) { // take the short way round
        b = {-b.x, -b.y, -b.z, -b.w};
        c = -c;
    }
    float ka = 1 - t;
    float kb = t;
    if (c < 0.9995f) {
        const float theta = std::acos(c);
        const float s = std::sin(theta);
        ka = std::sin((1 - t) * theta) / s;
        kb = std::sin(t * theta) / s;
    }
    Quat r{ka * a.x + kb * b.x, ka * a.y + kb * b.y, ka * a.z + kb * b.z, ka * a.w + kb * b.w};
    const float l = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    return l > 0 ? Quat{r.x / l, r.y / l, r.z / l, r.w / l} : Quat{};
}

Mat4 matrix_from(Quat q, Vec3 t) {
    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    Mat4 r;
    r.m[0] = {1 - 2 * (yy + zz), 2 * (xy - wz), 2 * (xz + wy), t.x};
    r.m[1] = {2 * (xy + wz), 1 - 2 * (xx + zz), 2 * (yz - wx), t.y};
    r.m[2] = {2 * (xz - wy), 2 * (yz + wx), 1 - 2 * (xx + yy), t.z};
    r.m[3] = {0, 0, 0, 1};
    return r;
}

Mat4 interpolate_rigid(const Mat4& a, const Mat4& b, float t) {
    if (t <= 0) {
        return a;
    }
    if (t >= 1) {
        return b;
    }
    const Vec3 ta{a.m[0][3], a.m[1][3], a.m[2][3]};
    const Vec3 tb{b.m[0][3], b.m[1][3], b.m[2][3]};
    return matrix_from(slerp(quat_from_matrix(a), quat_from_matrix(b), t), ta + (tb - ta) * t);
}

} // namespace oe::render
