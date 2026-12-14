#include "oe/render/camera.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>

using namespace oe;
using namespace oe::render;

namespace {

bool near(Vec3 a, Vec3 b, float eps = 1e-4f) {
    return length(a - b) < eps;
}

// Projects a world point to normalized device coordinates (x, y, depth).
Vec3 project(const Mat4& m, Vec3 p) {
    float c[4];
    for (int i = 0; i < 4; ++i) {
        c[i] = m.m[i][0] * p.x + m.m[i][1] * p.y + m.m[i][2] * p.z + m.m[i][3];
    }
    return {c[0] / c[3], c[1] / c[3], c[2] / c[3]};
}

Mat4 rotation_z(float a) {
    Mat4 r;
    r.m[0] = {std::cos(a), -std::sin(a), 0, 0};
    r.m[1] = {std::sin(a), std::cos(a), 0, 0};
    return r;
}

} // namespace

TEST_CASE("matrix products and rigid inverses") {
    const Mat4 m = translation({1, 2, 3}) * rotation_z(0.7f);
    CHECK(near(transform_point(m, {1, 0, 0}), {1 + std::cos(0.7f), 2 + std::sin(0.7f), 3}));
    CHECK(near(transform_direction(m, {1, 0, 0}), {std::cos(0.7f), std::sin(0.7f), 0}));
    const Mat4 id = inverse_rigid(m) * m;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            CHECK(id.m[i][j] == doctest::Approx(i == j ? 1.0 : 0.0).epsilon(1e-5));
        }
    }
    Mat3 r;
    r.m[0] = {0, -1, 0};
    r.m[1] = {1, 0, 0};
    CHECK(near(transform_point(affine(r, {10, 0, 0}), {1, 0, 0}), {10, 1, 0}));
}

TEST_CASE("quaternions round-trip and interpolate") {
    const Mat4 a = rotation_z(0.0f);
    const Mat4 b = rotation_z(1.0f);
    const Mat4 back = matrix_from(quat_from_matrix(b), {});
    CHECK(near(transform_direction(back, {1, 0, 0}), transform_direction(b, {1, 0, 0})));
    const Mat4 half = interpolate_rigid(translation({0, 0, 0}) * a, translation({2, 0, 0}) * b, 0.5f);
    CHECK(near(transform_direction(half, {1, 0, 0}), {std::cos(0.5f), std::sin(0.5f), 0}));
    CHECK(near(transform_point(half, {0, 0, 0}), {1, 0, 0}));
    // Rotations by more than 90 degrees about other axes survive the round trip.
    Mat4 x;
    x.m[1] = {0, -1, 0, 0};
    x.m[2] = {0, 0, -1, 0};
    CHECK(near(transform_direction(matrix_from(quat_from_matrix(x), {}), {0, 1, 0}), {0, -1, 0}));
}

TEST_CASE("camera looks at its target with reversed depth") {
    OrbitCamera cam;
    cam.target = {100, 50, 0};
    cam.yaw = 0;
    cam.pitch = 0.5f;
    cam.distance = 200;
    const Vec3 eye = cam.eye();
    CHECK(eye.y < cam.target.y); // yaw 0 looks towards +Y
    CHECK(eye.z > 0);            // positive pitch looks down
    CHECK(length(eye - cam.target) == doctest::Approx(200));
    const Mat4 vp = cam.projection(1.5f) * cam.view();
    const Vec3 c = project(vp, cam.target);
    CHECK(c.x == doctest::Approx(0).epsilon(1e-4));
    CHECK(c.y == doctest::Approx(0).epsilon(1e-4));
    CHECK(c.z > 0);
    CHECK(c.z < 1);
    // +X is on the right of the screen when looking towards +Y, +Z is up.
    CHECK(project(vp, cam.target + Vec3{10, 0, 0}).x > 0);
    CHECK(project(vp, cam.target + Vec3{0, 0, 10}).y > 0);
    // Farther points get smaller depth.
    CHECK(project(vp, cam.target + Vec3{0, 500, 0}).z < c.z);
    const Mat4 p = perspective_reverse_z(std::numbers::pi_v<float> / 2, 1, 2);
    CHECK(project(p, {0, 0, -2}).z == doctest::Approx(1));
}
