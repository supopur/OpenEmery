#include "oe/render/camera.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace oe;
using namespace oe::render;

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
const Vec2 kSize{1600, 900};
const float kAspect = kSize.x / kSize.y;

bool close(Vec3 a, Vec3 b, float by = 1e-3f) {
    return length(a - b) < by;
}

bool finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool finite(const Camera& c) {
    const Mat4 m = c.projection(kAspect) * c.view();
    for (const auto& row : m.m) {
        for (const float v : row) {
            if (!std::isfinite(v)) {
                return false;
            }
        }
    }
    return finite(c.pivot) && finite(c.eye());
}

// Where a world point is in a picture of kSize, from the top left.
Vec2 pixel(const Camera& c, Vec3 p) {
    const Mat4 m = c.projection(kAspect) * c.view();
    const float x = m.m[0][0] * p.x + m.m[0][1] * p.y + m.m[0][2] * p.z + m.m[0][3];
    const float y = m.m[1][0] * p.x + m.m[1][1] * p.y + m.m[1][2] * p.z + m.m[1][3];
    const float w = m.m[3][0] * p.x + m.m[3][1] * p.y + m.m[3][2] * p.z + m.m[3][3];
    REQUIRE(w > 0);
    return {(x / w + 1) / 2 * kSize.x, (1 - y / w) / 2 * kSize.y};
}

bool same_pixel(Vec2 a, Vec2 b, float by = 0.5f) {
    return std::abs(a.x - b.x) < by && std::abs(a.y - b.y) < by;
}

Camera at(float yaw, float pitch, bool orthographic) {
    Camera c;
    c.pivot = {100, 200, 30};
    c.distance = 2000;
    c.look_along(yaw, pitch);
    c.set_orthographic(orthographic);
    return c;
}

} // namespace

TEST_CASE("camera looks along its angles with Z up, at any pitch") {
    for (const float yaw : {0.0f, 1.0f, -2.5f}) {
        for (const float pitch : {0.0f, 0.5f, -1.2f, kPi / 2, -kPi / 2}) {
            Camera c;
            c.look_along(yaw, pitch);
            const float cp = std::cos(pitch);
            CHECK(close(c.forward(), {std::sin(yaw) * cp, std::cos(yaw) * cp, -std::sin(pitch)}));
            CHECK(close(c.right(), {std::cos(yaw), -std::sin(yaw), 0}));
            CHECK(c.up().z >= -1e-4f);
            CHECK(c.yaw() == doctest::Approx(yaw).epsilon(1e-3));
            CHECK(c.pitch() == doctest::Approx(pitch).epsilon(1e-3));
        }
    }
    const Camera c = at(0, 0.4f, false);
    CHECK(close(c.eye() + c.forward() * c.distance, c.pivot));
    CHECK(c.eye().z > c.pivot.z); // looking down from above
    CHECK(same_pixel(pixel(c, c.pivot), {kSize.x / 2, kSize.y / 2}));
}

TEST_CASE("camera turntable orbit keeps Z up, goes over the poles and under the ground") {
    Camera c = at(0, 0, false);
    c.orbit(0, kPi / 4);
    CHECK(c.pitch() == doctest::Approx(kPi / 4));
    CHECK(std::abs(c.right().z) < 1e-4f);
    c.orbit(kPi / 2, 0);
    CHECK(c.yaw() == doctest::Approx(kPi / 2));
    CHECK(c.pitch() == doctest::Approx(kPi / 4));
    // Under the pivot, looking up: nothing stops it.
    c.orbit(0, -kPi * 0.75f);
    CHECK(c.eye().z < c.pivot.z);
    CHECK(std::abs(c.right().z) < 1e-4f);
    // Over the pole the picture is upside down, not broken.
    Camera over = at(0, 1.4f, false);
    over.orbit(0, 0.4f);
    CHECK(over.up().z < 0);
    CHECK(finite(over));
    // Around another point: it stays where it is on screen.
    Camera around = at(0.3f, 0.6f, false);
    const Vec3 other{400, 500, -50};
    const Vec2 before = pixel(around, other);
    around.orbit(0.4f, -0.2f, other);
    CHECK(same_pixel(pixel(around, other), before));
    CHECK_FALSE(close(around.pivot, {100, 200, 30}, 1));
}

TEST_CASE("camera trackball turns around the view's own axes") {
    Camera c = at(0, kPi / 2, false); // from above
    c.tumble(0, 0.5f, c.pivot);
    CHECK(c.pitch() == doctest::Approx(kPi / 2 - 0.5f).epsilon(1e-3));
    c.tumble(0.7f, 0, c.pivot);
    CHECK(std::abs(c.right().z) > 0.1f); // the horizon tilts, which the turntable never does
    CHECK(finite(c));
}

TEST_CASE("camera pan in front, side and top views moves the screen's axes") {
    struct View {
        const char* name;
        float yaw, pitch;
        Vec3 right, up; // the world axes of the picture
    };
    const View views[] = {{"front", 0, 0, {1, 0, 0}, {0, 0, 1}},
                          {"side", -kPi / 2, 0, {0, 1, 0}, {0, 0, 1}},
                          {"top", 0, kPi / 2, {1, 0, 0}, {0, 1, 0}}};
    for (const View& v : views) {
        for (const bool orthographic : {false, true}) {
            CAPTURE(v.name);
            CAPTURE(orthographic);
            const Camera start = at(v.yaw, v.pitch, orthographic);
            // The pointer goes right: the view moves left, so that the scene follows the pointer.
            Camera c = start;
            c.pan(100, 0, kSize.y);
            Vec3 moved = c.pivot - start.pivot;
            CHECK(length(moved) > 1);
            CHECK(close(normalize(moved), v.right * -1.0f));
            // The pointer goes down: the view moves up. In front and side views that is Z.
            c = start;
            c.pan(0, 100, kSize.y);
            moved = c.pivot - start.pivot;
            CHECK(close(normalize(moved), v.up));
            CHECK(c.orientation == start.orientation);
            CHECK(c.distance == start.distance);
        }
    }
}

TEST_CASE("camera pan keeps what is under the pointer under it") {
    for (const bool orthographic : {false, true}) {
        CAPTURE(orthographic);
        const Camera start = at(0.4f, 0.7f, orthographic);
        const Vec2 from{300, 650}, by{220, -140};
        Camera c = start;
        const Vec3 grabbed = c.point_at(from, kSize, orthographic ? c.eye_distance() : c.distance);
        CHECK(same_pixel(pixel(c, grabbed), from));
        c.pan(by.x, by.y, kSize.y);
        CHECK(same_pixel(pixel(c, grabbed), {from.x + by.x, from.y + by.y}));
        // Perspective: a point nearer than the pivot, grabbed at its own depth.
        if (!orthographic) {
            c = start;
            const Vec3 near = c.point_at(from, kSize, c.depth_of(c.pivot) * 0.7f);
            c.pan(by.x, by.y, kSize.y, c.depth_of(near));
            CHECK(same_pixel(pixel(c, near), {from.x + by.x, from.y + by.y}));
        }
        // Orthographic: whatever the depth, exactly.
        if (orthographic) {
            c = start;
            const Vec3 deep = grabbed + c.forward() * 400.0f;
            const Vec2 was = pixel(c, deep);
            c.pan(by.x, by.y, kSize.y);
            CHECK(same_pixel(pixel(c, deep), {was.x + by.x, was.y + by.y}, 2));
        }
    }
}

TEST_CASE("camera zoom keeps the point it zooms about under the pointer") {
    for (const bool orthographic : {false, true}) {
        CAPTURE(orthographic);
        const Camera start = at(-0.8f, 0.5f, orthographic);
        const Vec2 pointer{1250, 200};
        const float depth = orthographic ? start.eye_distance() : start.distance;
        const Vec3 about = start.point_at(pointer, kSize, depth);
        Camera c = start;
        c.zoom(0.5f, about);
        CHECK(c.distance == doctest::Approx(1000));
        CHECK(same_pixel(pixel(c, about), pointer));
        c.zoom(4, about);
        CHECK(same_pixel(pixel(c, about), pointer));
        // What is framed scales with it: the same in both lenses.
        CHECK(c.half_height() == doctest::Approx(start.half_height() * 2));
    }
    // The plain zoom keeps the pivot in the middle, within the limits.
    Camera c = at(0, 0.5f, false);
    const Vec3 pivot = c.pivot;
    c.zoom(1e-6f, 50, 5000);
    CHECK(c.distance == doctest::Approx(50));
    c.zoom(1e6f, 50, 5000);
    CHECK(c.distance == doctest::Approx(5000));
    CHECK(close(c.pivot, pivot));
}

TEST_CASE("camera axis view is orthographic until it is orbited") {
    Camera c = at(0.6f, 0.4f, false);
    Camera top;
    top.look_along(0, kPi / 2);
    c.look_from(top.orientation);
    CHECK(c.orthographic);
    CHECK(close(c.forward(), {0, 0, -1}));
    CHECK(close(c.up(), {0, 1, 0}));
    c.look_from(top.orientation); // again: still ends with an orbit
    c.orbit(0.1f, -0.1f);
    CHECK_FALSE(c.orthographic);
    CHECK_FALSE(c.from_axis);
    // Orthographic by choice stays, through axis views and orbits.
    c.set_orthographic(true);
    c.look_from(top.orientation);
    c.orbit(0.3f, -0.2f);
    CHECK(c.orthographic);
}

TEST_CASE("camera switching between perspective and orthographic keeps the framing") {
    Camera c = at(0.5f, 0.6f, false);
    const Vec3 point = c.pivot + c.right() * 300.0f + c.up() * -200.0f; // in the pivot's plane
    const Vec2 was = pixel(c, point);
    c.set_orthographic(true);
    CHECK(c.lens_fov() <= Camera::kOrthoFov * 1.001f);
    CHECK(c.eye_distance() >= Camera::kOrthoEye);
    CHECK(same_pixel(pixel(c, point), was));
    c.set_orthographic(false);
    CHECK(same_pixel(pixel(c, point), was));
}

TEST_CASE("camera framing puts the whole box in view, filling it") {
    const Aabb boxes[] = {{{-100, -50, 0}, {100, 50, 30}},
                          {{-16000, -16000, -200}, {16000, 16000, 900}},
                          {{5, 5, 0}, {25, 25, 800}}};
    for (const Aabb& box : boxes) {
        for (const bool orthographic : {false, true}) {
            for (const float aspect : {kAspect, 0.6f}) {
                CAPTURE(orthographic);
                CAPTURE(aspect);
                Camera c = at(0.7f, 0.5f, orthographic);
                const Quat before = c.orientation;
                c.frame(box, aspect);
                CHECK(c.orientation == before);
                const Mat4 m = c.projection(aspect) * c.view();
                float furthest = 0;
                for (int i = 0; i < 8; ++i) {
                    const Vec3 p{(i & 1) ? box.max.x : box.min.x, (i & 2) ? box.max.y : box.min.y,
                                 (i & 4) ? box.max.z : box.min.z};
                    const float x = m.m[0][0] * p.x + m.m[0][1] * p.y + m.m[0][2] * p.z + m.m[0][3];
                    const float y = m.m[1][0] * p.x + m.m[1][1] * p.y + m.m[1][2] * p.z + m.m[1][3];
                    const float w = m.m[3][0] * p.x + m.m[3][1] * p.y + m.m[3][2] * p.z + m.m[3][3];
                    REQUIRE(w > 0);
                    furthest = std::max({furthest, std::abs(x / w), std::abs(y / w)});
                }
                CHECK(furthest <= 1);
                CHECK(furthest > 0.75f);
            }
        }
    }
}

TEST_CASE("camera stays finite at the poles, at no distance and with empty input") {
    Camera c = at(0, kPi / 2, false);
    c.orbit(0, kPi); // straight through to looking up
    CHECK(finite(c));
    CHECK(c.pitch() == doctest::Approx(-kPi / 2).epsilon(1e-3));
    c.distance = 0;
    CHECK(finite(c));
    c.zoom(0.5f);
    c.zoom(0.0f);
    c.zoom(-1.0f);
    c.zoom(std::nanf(""));
    CHECK(finite(c));
    CHECK(c.distance >= Camera::kMinDistance);
    c.pan(10, 10, 0);
    c.orbit(std::nanf(""), 0);
    c.tumble(0, std::nanf(""), c.pivot);
    CHECK(finite(c));
    c.frame({{1, 1, 1}, {1, 1, 1}}, 0);
    CHECK(finite(c));
    CHECK(c.distance >= 1);
    c.set_orthographic(true);
    c.distance = 0;
    CHECK(finite(c));
    CHECK(finite(c.point_at({0, 0}, {0, 0}, 10)));
}

TEST_CASE("camera near plane follows the distance") {
    Camera c = at(0, 0.5f, false);
    c.distance = 20;
    CHECK(c.near_plane() == doctest::Approx(0.1f));
    c.distance = 20000;
    CHECK(c.near_plane() == doctest::Approx(100));
    c.set_orthographic(true);
    CHECK(c.near_plane() < c.eye_distance() * 0.1f);
}

TEST_CASE("camera flying keeps the eye while turning, and slides over the ground") {
    Camera c = at(0.3f, 0.4f, true);
    c.set_orthographic(false);
    const Vec3 eye = c.eye();
    c.turn(0.5f, -0.3f);
    CHECK(close(c.eye(), eye, 0.01f));
    CHECK(c.yaw() == doctest::Approx(0.8f));
    const Vec3 pivot = c.pivot;
    c.move({0, 0, 25});
    CHECK(close(c.pivot, pivot + Vec3{0, 0, 25}));
    c.slide(0, 100);
    CHECK(c.pivot.z == doctest::Approx(pivot.z + 25));
    CHECK(length(c.pivot - pivot - Vec3{0, 0, 25}) == doctest::Approx(100));
}

TEST_CASE("camera transition glides to the view and lets go when the camera is moved") {
    Camera camera = at(0, 0.5f, false);
    Camera goal = camera;
    goal.look_along(kPi / 2, 0);
    goal.distance = 500;
    goal.pivot = {0, 0, 0};
    CameraTransition t;
    t.start(camera, goal);
    CHECK(t.active());
    t.update(camera, CameraTransition::kSeconds / 2);
    CHECK(t.active());
    CHECK(camera.distance == doctest::Approx(1000)); // halfway in zoom steps
    CHECK(t.goal(camera) == goal);
    t.update(camera, CameraTransition::kSeconds);
    CHECK_FALSE(t.active());
    CHECK(camera == goal);

    t.start(camera, at(1, 1, false));
    t.update(camera, 0.05f);
    camera.orbit(0.2f, 0); // the user takes over
    const Camera theirs = camera;
    CHECK(t.goal(camera) == theirs);
    t.update(camera, 1);
    CHECK_FALSE(t.active());
    CHECK(camera == theirs);
    // No time: there at once.
    t.start(camera, goal, 0);
    CHECK(camera == goal);
    CHECK_FALSE(t.active());
}
