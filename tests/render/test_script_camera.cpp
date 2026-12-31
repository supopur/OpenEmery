// What scripts ask of a view's camera.
#include "oe/render/script_camera.hpp"

#include <doctest/doctest.h>

using namespace oe;
using namespace oe::render;

namespace {

Camera player_camera() {
    Camera c;
    c.pivot = {0, 0, 0};
    c.look_along(0, 0.8f);
    c.distance = 1000;
    return c;
}

ScriptCameraScene at(double time, bool cutscene = false) {
    ScriptCameraScene s;
    s.time = time;
    s.cutscene = cutscene;
    return s;
}

} // namespace

TEST_CASE("render script camera: a map starts looking at the terrain from its saved eye") {
    const model::Heightfield ground{2, 2, 10000, {-5000, -5000}, {-1000, -1000, -1000, -1000}};
    Camera camera = player_camera();
    set_map_camera(camera, {"", {500, 300, 1500}, 180, 45, 0}, ground);
    CHECK(camera.eye().x == doctest::Approx(500));
    CHECK(camera.eye().z == doctest::Approx(1500));
    CHECK(camera.pivot.x == doctest::Approx(-2000));
    CHECK(camera.pivot.y == doctest::Approx(300));
    CHECK(camera.pivot.z == doctest::Approx(-1000));

    const Camera valid = camera;
    set_map_camera(camera, {}, ground);
    CHECK(camera == valid);
    set_map_camera(camera, {"", {0, 0, -1100}, 0, 45, 0}, ground);
    CHECK(camera == valid);
    set_map_camera(camera, {"", {4900, 0, 1500}, 0, 45, 0}, ground);
    CHECK(camera == valid);
}

TEST_CASE("render map scrolling follows the heading and samples the ground ahead") {
    // Looking east, the ground rises by one unit for every ten units travelled.
    const model::Heightfield slope{2, 2, 10000, {-5000, -5000}, {-500, 500, -500, 500}};
    Camera camera = player_camera();
    camera.look_along(1.5707963f, 0.8f);
    const Vec3 eye = camera.eye();
    const float ground = (eye.x + 4500 * camera.forward().x) / 10;
    const float height = eye.z - ground;
    scroll_map_camera(camera, {0.1f, 0.2f}, slope);
    CHECK(camera.pivot.x == doctest::Approx(height * 0.2f));
    CHECK(camera.pivot.y == doctest::Approx(-height * 0.1f));
}

TEST_CASE("render map scrolling stops at the boundary and allows a view outside to return") {
    const model::Heightfield ground{2, 2, 1000, {-500, -500}, {0, 0, 0, 0}};
    Camera camera = player_camera();
    camera.look_along(0, 0);
    scroll_map_camera(camera, {5, -5}, ground);
    CHECK(camera.pivot.x == 500);
    CHECK(camera.pivot.y == -500);
    camera.pivot.x = 900;
    scroll_map_camera(camera, {1, 0}, ground);
    CHECK(camera.pivot.x == 900);
    scroll_map_camera(camera, {-1, 0}, ground);
    CHECK(camera.pivot.x == doctest::Approx(700));
}

TEST_CASE("render script camera: a short opening move finished before the first frame") {
    ScriptCameraDriver driver;
    Camera camera = player_camera();
    model::ScriptCamera state;
    state.move = 1;
    state.eye = {500, 600, 700};
    state.forward = model::camera_forward(0, 45);
    state.seconds = 0.1f;
    SUBCASE("the cutscene still holds its shot") {
        driver.apply(camera, state, at(1, true));
        CHECK_FALSE(driver.moving());
        CHECK(camera.eye().x == doctest::Approx(500).epsilon(0.001));
        CHECK(camera.eye().y == doctest::Approx(600).epsilon(0.001));
    }
    SUBCASE("late joins during gameplay keep their own view") {
        const auto initial = camera;
        driver.apply(camera, state, at(1));
        CHECK(camera == initial);
    }
}

TEST_CASE("render script camera: a move ends at the asked pose after its time") {
    ScriptCameraDriver driver;
    Camera camera = player_camera();
    model::ScriptCamera state;
    driver.apply(camera, state, at(0));

    state.move = 1;
    state.eye = {500, 600, 700};
    state.forward = model::camera_forward(0, 45); // towards +X
    state.seconds = 2;
    state.move_started = 10;
    driver.apply(camera, state, at(11));
    CHECK(driver.moving());
    CHECK(camera.eye().x > player_camera().eye().x);
    CHECK(camera.eye().x < 500);
    camera.pivot.x += 4000; // the player cannot drag a moving camera away
    driver.apply(camera, state, at(12));
    CHECK(!driver.moving());
    CHECK(camera.eye().x == doctest::Approx(500).epsilon(0.001));
    CHECK(camera.eye().y == doctest::Approx(600).epsilon(0.001));
    CHECK(camera.eye().z == doctest::Approx(700).epsilon(0.001));
    CHECK(camera_direction(camera).x == doctest::Approx(state.forward.x).epsilon(0.001));
    CHECK(camera.pivot.z == doctest::Approx(0).epsilon(0.01)); // the point looked at is on the ground
}

TEST_CASE("render script camera: a cut-scene remembers the player's camera and restores it") {
    ScriptCameraDriver driver;
    Camera camera = player_camera();
    model::ScriptCamera state;
    driver.apply(camera, state, at(0));
    state.move = 1;
    state.eye = {900, 900, 900};
    state.forward = model::camera_forward(90, 40);
    state.move_started = 1;
    driver.apply(camera, state, at(1, true));
    CHECK(camera.eye().x == doctest::Approx(900).epsilon(0.001));

    state.move = 2;
    state.restore = true;
    state.forward = {};
    state.seconds = 1;
    state.move_started = 2;
    driver.apply(camera, state, at(2));
    driver.apply(camera, state, at(3));
    CHECK(camera.pivot.x == doctest::Approx(0));
    CHECK(camera.yaw() == doctest::Approx(0));
    CHECK(camera.distance == doctest::Approx(1000));
}

TEST_CASE("render script camera: locks, follow, turn and shake") {
    ScriptCameraDriver driver;
    Camera camera = player_camera();
    model::ScriptCamera state;
    driver.apply(camera, state, at(0));

    state.locks = model::kCameraLockRotate;
    camera.look_along(1.0f, camera.pitch());
    camera.pivot.x = 50;
    driver.apply(camera, state, at(0.1));
    CHECK(camera.yaw() == doctest::Approx(0).epsilon(0.001));
    CHECK(camera.pivot.x == doctest::Approx(50)); // moving is still allowed

    state.locks = 0;
    state.follow = 7;
    auto scene = at(1);
    scene.object_position = [](std::uint32_t id) { return id == 7 ? std::optional<Vec3>{{300, 0, 0}} : std::nullopt; };
    driver.apply(camera, state, scene);
    CHECK(camera.pivot.x == doctest::Approx(300));

    state.follow = 0;
    state.spin = 1;
    state.spin_rate = 0.5f;
    state.spin_angle = 1.0f;
    state.spin_started = 2;
    driver.apply(camera, state, at(2));
    driver.apply(camera, state, at(10)); // long past: only the angle asked for
    CHECK(camera.yaw() == doctest::Approx(-1.0f));

    state.shake = 1;
    state.shake_strength = 2;
    state.shake_seconds = 1;
    state.shake_started = 20;
    const Vec3 still = camera.pivot;
    driver.apply(camera, state, at(20.1));
    CHECK(camera.pivot.y != doctest::Approx(still.y));
    driver.apply(camera, state, at(22));
    CHECK(camera.pivot.x == doctest::Approx(still.x));
    CHECK(camera.pivot.y == doctest::Approx(still.y));
}
