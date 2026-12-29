// Blender's G, R and S: what the pointer, the axis keys and typed numbers make of a transform.

#include "oe/editor/modal.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>

using namespace oe;
using editor::ModalKind;
using editor::ModalTransform;

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// Looking straight down at the origin, north up: +X is right, +Y up on the screen.
editor::PickView above() {
    return {render::look_at({0, 0, 1000}, {0, 0, 0}, {0, 1, 0}),
            render::perspective_reverse_z(0.9f, 1.6f, 1),
            {1280, 800}};
}

// From the south, level: +X is right, +Z up.
editor::PickView front() {
    return {render::look_at({0, -1000, 0}, {0, 0, 0}, {0, 0, 1}),
            render::perspective_reverse_z(0.9f, 1.6f, 1),
            {1280, 800}};
}

ModalTransform start(ModalKind kind, Vec2 pointer = {740, 400}) {
    return {kind, {0, 0, 0}, Mat3{}, pointer};
}

} // namespace

TEST_CASE("editor modal: a grab follows the pointer, held to an axis or a plane") {
    ModalTransform t = start(ModalKind::Grab);
    const auto view = above();
    editor::Motion m = t.motion(view, {840, 500}, {});
    CHECK(m.move.x > 50);
    CHECK(m.move.y < -50);
    CHECK(std::abs(m.move.z) < 0.01f);
    t.constrain(0, false); // X
    m = t.motion(view, {840, 500}, {});
    CHECK(m.move.x > 50);
    CHECK(m.move.y == 0);
    t.constrain(2, true); // Shift+Z: the ground
    CHECK(std::abs(t.motion(view, {840, 500}, {}).move.z) < 0.01f);
    t.constrain(2, true); // again: free
    CHECK(t.axis() == -1);
    // Z seen end on: nothing to follow.
    ModalTransform end_on = start(ModalKind::Grab, {640, 400});
    end_on.constrain(2, false);
    CHECK(end_on.motion(view, {660, 400}, {}).move == Vec3{});
}

TEST_CASE("editor modal: a typed number is metres along the held axis") {
    ModalTransform t = start(ModalKind::Grab);
    t.constrain(1, false);
    for (const char c : std::string("-1,55")) {
        t.type(c);
    }
    t.erase();
    REQUIRE(t.typed());
    CHECK(*t.typed() == doctest::Approx(-1.5f));
    const editor::Motion m = t.motion(above(), {900, 100}, {});
    CHECK(m.move.y == doctest::Approx(-1.5f * editor::kUnitsPerMetre));
    CHECK(m.move.x == 0);
    CHECK(t.status(m) == "Grab Y: -1.50 m  [-1.5]");
    t.type('-'); // turns it round
    CHECK(*t.typed() == doctest::Approx(1.5f));
}

TEST_CASE("editor modal: a free grab keeps to the ground only when asked") {
    ModalTransform t = start(ModalKind::Grab);
    // Looking down at a slant.
    const editor::PickView view{render::look_at({0, -700, 700}, {0, 0, 0}, {0, 0, 1}),
                                render::perspective_reverse_z(0.9f, 1.6f, 1),
                                {1280, 800}};
    CHECK(t.motion(view, {740, 300}, {}).move.z > 10);
    t.keep_on_ground(true);
    const editor::Motion m = t.motion(view, {740, 300}, {});
    CHECK(std::abs(m.move.z) < 0.01f);
    CHECK(m.move.y > 10);
    // From the side it moves up, ground or not.
    CHECK(t.motion(front(), {740, 300}, {}).move.z > 10);
}

TEST_CASE("editor modal: a turn follows the pointer round the pivot, or the typed degrees") {
    ModalTransform t = start(ModalKind::Rotate); // right of the pivot
    const auto view = above();
    editor::Motion m = t.motion(view, {640, 300}, {}); // above it: a quarter counter-clockwise
    CHECK(m.angle == doctest::Approx(kPi / 2));
    CHECK(m.axis.z == doctest::Approx(1));
    t.constrain(2, true); // a turn knows no planes
    CHECK_FALSE(t.plane());
    CHECK(t.motion(view, {640, 300}, {}).angle == doctest::Approx(kPi / 2));
    t.type('4');
    t.type('5');
    m = t.motion(view, {640, 300}, {});
    CHECK(m.angle == doctest::Approx(kPi / 4));
}

TEST_CASE("editor modal: a scale is the distance from the pivot, on the held axes") {
    ModalTransform t = start(ModalKind::Scale); // 100 pixels from the pivot
    const auto view = above();
    editor::Motion m = t.motion(view, {840, 400}, {});
    CHECK(m.factors.x == doctest::Approx(2));
    CHECK(m.factors.z == doctest::Approx(2));
    t.constrain(0, false);
    m = t.motion(view, {840, 400}, {});
    CHECK(m.factors.x == doctest::Approx(2));
    CHECK(m.factors.y == 1);
    t.constrain(0, true);
    t.type('0');
    t.type('.');
    t.type('5');
    m = t.motion(view, {840, 400}, {});
    CHECK(m.factors.x == 1);
    CHECK(m.factors.y == doctest::Approx(0.5f));
    CHECK(m.factors.z == doctest::Approx(0.5f));
}
