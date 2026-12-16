#include "oe/render/camera.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

using namespace oe;
using namespace oe::render;

namespace {

bool close(Vec3 a, Vec3 b) {
    return length(a - b) < 1e-3f;
}

} // namespace

TEST_CASE("camera dragging keeps the pitch short of straight down and the zoom in its limits") {
    OrbitCamera c;
    c.drag_orbit(0, 100000);
    CHECK(c.pitch == doctest::Approx(1.5f));
    c.drag_orbit(0, -100000);
    CHECK(c.pitch == doctest::Approx(-1.5f));
    c.zoom(1000, 10, 500);
    CHECK(c.distance == doctest::Approx(10));
    c.zoom(-1000, 10, 500);
    CHECK(c.distance == doctest::Approx(500));
}

TEST_CASE("camera looking around keeps the eye, flying keeps the direction") {
    OrbitCamera c;
    c.target = {10, 20, 30};
    const Vec3 eye = c.eye();
    c.look(120, -40);
    CHECK(close(c.eye(), eye));
    CHECK_FALSE(close(c.target, {10, 20, 30}));

    const float yaw = c.yaw, pitch = c.pitch;
    const Vec3 before = c.eye();
    c.fly(0, 50, 0);
    CHECK(c.yaw == yaw);
    CHECK(c.pitch == pitch);
    CHECK(length(c.eye() - before) == doctest::Approx(50));
    c.fly(0, 0, 25);
    CHECK(c.eye().z - before.z == doctest::Approx(50 * -std::sin(pitch) + 25));
}

TEST_CASE("camera framing looks at the middle of the sphere from outside it") {
    OrbitCamera c;
    c.frame({5, 6, 7}, 100);
    CHECK(close(c.target, {5, 6, 7}));
    CHECK(length(c.eye() - c.target) > 100);
}

TEST_CASE("camera with a narrow lens sees the target as large, from far back") {
    OrbitCamera c;
    c.target = {10, 20, 30};
    c.distance = 500;
    const float wide_half_height = c.distance * std::tan(c.vertical_fov / 2);
    c.set_lens(OrbitCamera::kNarrowFov);
    CHECK(c.narrow());
    CHECK(c.distance * std::tan(c.vertical_fov / 2) == doctest::Approx(wide_half_height));
    CHECK(c.logical_distance() == doctest::Approx(500));
    // Zoom limits stay those of the default lens.
    c.zoom(1000, 100, 900);
    CHECK(c.logical_distance() == doctest::Approx(100));
    c.set_lens(OrbitCamera::kDefaultFov);
    CHECK(c.distance == doctest::Approx(100));
}

TEST_CASE("camera looks straight down with the chosen way up") {
    OrbitCamera c;
    c.yaw = 0;
    c.pitch = 1.57079632679f;
    c.distance = 100;
    const Mat4 view = c.view();
    // +Y is up in the picture and +X to the right.
    CHECK(close(transform_direction(view, {0, 1, 0}), {0, 1, 0}));
    CHECK(close(transform_direction(view, {1, 0, 0}), {1, 0, 0}));
}
