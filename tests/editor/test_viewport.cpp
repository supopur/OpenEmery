#include "oe/editor/viewport_controller.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>

using namespace oe;
using render::operator-;
using render::operator*;
using render::operator+;
using editor::ViewSide;

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

render::Camera start() {
    render::Camera c;
    c.pivot = {0, 0, 0};
    c.look_along(0, 0.6f);
    c.distance = 1000;
    return c;
}

editor::ViewportInput frame(double time = 100) {
    editor::ViewportInput in;
    in.size = {1600, 900};
    in.pointer = {1200, 300};
    in.time = time;
    return in;
}

bool turned(const render::Camera& a, const render::Camera& b) {
    return render::length(a.forward() - b.forward()) > 1e-4f;
}

bool moved(const render::Camera& a, const render::Camera& b) {
    return render::length(a.pivot - b.pivot) > 0.1f;
}

} // namespace

TEST_CASE("editor viewport: the middle button orbits, pans with Shift and zooms with Ctrl") {
    editor::ViewportController controls;
    const editor::ViewportWorld world;
    const render::Camera before = start();

    render::Camera c = before;
    editor::ViewportInput in = frame();
    in.middle = true;
    in.drag = {40, 0};
    controls.input(c, in, world);
    CHECK(turned(c, before));
    CHECK_FALSE(moved(c, before));
    CHECK(c.distance == before.distance);

    c = before;
    in.shift = true;
    in.drag = {0, 40};
    controls.input(c, in, world);
    CHECK_FALSE(turned(c, before));
    CHECK(moved(c, before));
    CHECK(c.pivot.z > before.pivot.z); // dragging down moves the view up
    CHECK(c.distance == before.distance);

    c = before;
    in.shift = false;
    in.command = true;
    in.drag = {0, -40};
    controls.input(c, in, world);
    CHECK_FALSE(turned(c, before));
    CHECK(c.distance < before.distance); // up is nearer

    c = before; // without the button the pointer's movement does nothing
    in = frame();
    in.drag = {40, 40};
    controls.input(c, in, world);
    CHECK(c == before);
}

TEST_CASE("editor viewport: two fingers orbit, pan and zoom; a wheel and a pinch zoom") {
    editor::ViewportController controls;
    const editor::ViewportWorld world;
    const render::Camera before = start();
    const auto with = [&](auto&& change) {
        render::Camera c = before;
        editor::ViewportInput in = frame();
        change(in);
        controls.input(c, in, world);
        return c;
    };
    const auto swipe = [](editor::ViewportInput& in) {
        in.scroll = {1.5f, -2};
        in.touchpad = true;
    };
    render::Camera c = with(swipe);
    CHECK(turned(c, before));
    CHECK_FALSE(moved(c, before));
    c = with([&](auto& in) {
        swipe(in);
        in.shift = true;
    });
    CHECK_FALSE(turned(c, before));
    CHECK(moved(c, before));
    c = with([&](auto& in) {
        swipe(in);
        in.command = true;
    });
    CHECK_FALSE(turned(c, before));
    CHECK(c.distance < before.distance); // fingers up
    c = with([](auto& in) { in.scroll = {0, 1}; });
    CHECK(c.distance == doctest::Approx(880));
    CHECK_FALSE(turned(c, before));
    CHECK_FALSE(moved(c, before)); // towards the middle unless asked for the pointer
    c = with([](auto& in) { in.pinch = 2; });
    CHECK(c.distance == doctest::Approx(500));
}

TEST_CASE("editor viewport: zoom to the pointer and about what is under it") {
    editor::ViewportController controls;
    controls.options.zoom_to_pointer = true;
    editor::ViewportWorld world;
    const render::Camera before = start();
    editor::ViewportInput in = frame();
    in.scroll = {0, 2};

    render::Camera c = before;
    const Vec3 under = before.point_at(in.pointer, in.size, before.distance);
    controls.input(c, in, world);
    CHECK(moved(c, before));
    CHECK(render::length(c.point_at(in.pointer, in.size, c.depth_of(under)) - under) < 0.5f);

    // Auto depth: the surface under the pointer stays there.
    controls.options = {};
    controls.options.auto_depth = true;
    const Vec3 wall = before.point_at(in.pointer, in.size, 400);
    world.surface_at = [&](Vec2) { return std::optional(wall); };
    c = before;
    controls.input(c, in, world);
    CHECK(render::length(c.point_at(in.pointer, in.size, c.depth_of(wall)) - wall) < 0.5f);
    CHECK(c.depth_of(wall) < 400);

    // And it is what two fingers orbit around.
    c = before;
    editor::ViewportInput swipe = frame(200);
    swipe.scroll = {3, 1};
    swipe.touchpad = true;
    const float depth = c.depth_of(wall);
    controls.input(c, swipe, world);
    CHECK(turned(c, before));
    CHECK(c.depth_of(wall) == doctest::Approx(depth).epsilon(1e-3));
}

TEST_CASE("editor viewport: a zoom goes on until the ground, wherever the pivot is") {
    editor::ViewportController controls;
    editor::ViewportWorld world; // flat ground at z = 0
    world.ground_along = [](Vec3 eye, Vec3 direction) -> std::optional<Vec3> {
        if (eye.z <= 0 || direction.z >= 0) {
            return std::nullopt;
        }
        return eye + direction * (eye.z / -direction.z);
    };
    editor::ViewportInput in = frame();
    in.scroll = {0, 1};
    for (const float height : {-200.0f, 300.0f}) { // the pivot under the ground and in the air
        for (const bool to_pointer : {false, true}) {
            CAPTURE(height);
            CAPTURE(to_pointer);
            controls.options.zoom_to_pointer = to_pointer;
            in.pointer = {1000, 600};
            render::Camera c = start();
            c.pivot.z = height;
            const Vec3 eye = c.eye();
            const Vec3 aim = to_pointer ? c.point_at(in.pointer, in.size, c.distance) : c.pivot;
            const Vec3 target = *world.ground_along(eye, render::normalize(aim - eye));
            controls.input(c, in, world);
            // One notch goes the same share of the way to the ground.
            CHECK(render::length(c.eye() - target) ==
                  doctest::Approx(0.88f * render::length(eye - target)).epsilon(1e-3));
            CHECK_FALSE(turned(c, start()));
            for (int i = 0; i < 100; ++i) {
                controls.input(c, in, world);
                CHECK(c.eye().z > 0);
            }
            CHECK(render::length(c.eye() - target) < 5);
        }
    }

    // The keys do the same.
    render::Camera c = start();
    c.pivot.z = 300;
    for (int i = 0; i < 100; ++i) {
        controls.zoom(c, 1, world);
    }
    CHECK(c.eye().z > 0);
    CHECK(c.eye().z < 5);

    // Without ground ahead, and in an orthographic view, the pivot stays.
    c = start();
    c.look_along(0, -0.2f);
    const Vec3 pivot = c.pivot;
    controls.zoom(c, 1, world);
    CHECK(c.pivot == pivot);
    CHECK(c.distance == doctest::Approx(880));
    c = start();
    c.pivot.z = 300;
    c.set_orthographic(true);
    controls.zoom(c, 1, world);
    CHECK(c.pivot.z == 300);
    CHECK(c.distance == doctest::Approx(880));
}

TEST_CASE("editor viewport: orbit around the selection when asked") {
    editor::ViewportController controls;
    editor::ViewportWorld world;
    world.selection = Vec3{300, 0, 0};
    render::Camera c = start();
    editor::ViewportInput in = frame();
    in.middle = true;
    in.drag = {50, 0};
    controls.input(c, in, world);
    CHECK_FALSE(moved(c, start())); // the middle stays the middle
    controls.options.orbit_selection = true;
    c = start();
    in.middle = false;
    controls.input(c, in, world); // the button is let go
    in.middle = true;
    controls.input(c, in, world);
    CHECK(moved(c, start()));
    CHECK(render::length(c.pivot - *world.selection) == doctest::Approx(300));
}

TEST_CASE("editor viewport: axis views glide, are orthographic, and an orbit ends that") {
    editor::ViewportController controls;
    const editor::ViewportWorld world;
    render::Camera c = start();
    controls.look_from(c, ViewSide::Front, false);
    CHECK(controls.take_message() == "view: front");
    CHECK(c.orthographic);
    CHECK_FALSE(editor::side_of(c, false)); // on the way
    controls.update(c, 1);
    CHECK(editor::side_of(c, false) == ViewSide::Front);

    // Pan in the front view moves up and down.
    render::Camera panned = c;
    controls.pan(panned, {0, 50}, 900);
    CHECK(panned.pivot.z > c.pivot.z);
    CHECK(panned.pivot.x == doctest::Approx(c.pivot.x));
    CHECK(panned.pivot.y == doctest::Approx(c.pivot.y));
    CHECK(panned.orthographic);

    controls.orbit(c, {30, 10}, world);
    CHECK_FALSE(c.orthographic);
    CHECK(controls.take_message() == "view: perspective");

    controls.look_from(c, ViewSide::Top, false);
    controls.update(c, 1);
    controls.look_opposite(c, false);
    controls.update(c, 1);
    CHECK(editor::side_of(c, false) == ViewSide::Bottom);
    // Turned again before it arrives, from where it was going.
    controls.look_from(c, ViewSide::Front, false);
    controls.orbit_step(c, kPi / 2, 0, world);
    controls.update(c, 1);
    CHECK(render::length(c.forward() - Vec3{1, 0, 0}) < 1e-3f);

    controls.options.smooth = false;
    controls.look_from(c, ViewSide::Right, false);
    CHECK(editor::side_of(c, false) == ViewSide::Right); // there at once
}

TEST_CASE("editor viewport: upside down, dragging still turns the picture the same way") {
    editor::ViewportController controls;
    const editor::ViewportWorld world;
    // Where the pivot's right neighbour goes on a drag to the right tells the direction.
    const auto step = [&](float pitch) {
        render::Camera c = start();
        c.orbit(0, pitch - 0.6f);
        const Vec3 probe = c.pivot + c.right() * 100.0f;
        controls.orbit(c, {20, 0}, world);
        return render::dot(probe - c.pivot, c.forward());
    };
    CHECK(step(0.3f) * step(kPi - 0.3f) > 0);
}

TEST_CASE("editor viewport: framing glides from where the view was") {
    editor::ViewportController controls;
    render::Camera c = start();
    const render::Camera before = c;
    c.frame({{500, 500, 0}, {700, 700, 100}}, 1.6f);
    const render::Camera goal = c;
    controls.glide(c, before);
    CHECK(c == before);
    controls.update(c, 0.1f);
    CHECK(moved(c, before));
    CHECK(moved(c, goal));
    controls.update(c, 1);
    CHECK(c == goal);
}

TEST_CASE("editor viewport: fly navigation moves the eye, and leaving keeps or forgets it") {
    editor::ViewportController controls;
    const editor::ViewportWorld world;
    render::Camera c = start();
    controls.look_from(c, ViewSide::Top, false);
    controls.update(c, 1);
    const render::Camera before = c;
    controls.start_flying(c);
    CHECK(controls.flying());
    CHECK_FALSE(c.orthographic);
    // While flying the viewport's gestures are off.
    editor::ViewportInput in = frame();
    in.scroll = {0, 3};
    const render::Camera still = c;
    controls.input(c, in, world);
    CHECK(c == still);

    editor::FlyInput fly;
    fly.dt = 0.1f;
    fly.forward = 1;
    controls.fly(c, fly, world);
    CHECK(c.eye().z < still.eye().z); // forward is where it looks: down
    fly.forward = 0;
    fly.up = 1;
    const float height = c.eye().z;
    controls.fly(c, fly, world);
    CHECK(c.eye().z > height);
    const float slow = c.eye().z - height;
    fly.fast = true;
    const float again = c.eye().z;
    controls.fly(c, fly, world);
    CHECK(c.eye().z - again == doctest::Approx(slow * 3));
    fly = {};
    fly.look = {100, -50};
    const Vec3 eye = c.eye();
    controls.fly(c, fly, world);
    CHECK(render::length(c.eye() - eye) < 0.1f); // looking around keeps the eye

    controls.stop_flying(c, false);
    CHECK_FALSE(controls.flying());
    CHECK(c == before);
    controls.start_flying(c);
    controls.fly(c, fly, world);
    controls.stop_flying(c, true);
    CHECK_FALSE(c == before);
}
