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
