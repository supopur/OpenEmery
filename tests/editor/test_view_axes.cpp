#include "oe/editor/navigation.hpp"
#include "oe/editor/view_axes.hpp"
#include "oe/render/camera.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

using namespace oe;
using render::operator*;
using render::operator+;
using render::operator-;
using editor::ViewSide;

TEST_CASE("editor views: every side looks at the target from its axis, and is found again") {
    for (const bool vehicle : {false, true}) {
        for (int i = 0; i < 6; ++i) {
            const auto side = static_cast<ViewSide>(i);
            const Vec3 axis = editor::side_axis(side, vehicle);
            CHECK(render::length(axis + editor::side_axis(editor::opposite(side), vehicle)) < 1e-5f);
            const editor::ViewAngles a = editor::view_from(axis, vehicle);
            render::OrbitCamera c;
            c.yaw = a.yaw;
            c.pitch = a.pitch;
            c.distance = 100;
            CHECK(render::length(c.eye() - axis * 100.0f) < 1e-2f);
            const auto found = editor::axis_of(a);
            REQUIRE(found);
            CHECK(render::length(*found - axis) < 1e-3f);
        }
    }
    // A vehicle faces +X: its front view shows its front, and from above its front is up.
    CHECK(editor::side_axis(ViewSide::Front, true).x == 1);
    CHECK_FALSE(editor::axis_of({0.3f, 0.2f}));
}

TEST_CASE("editor navigation: a touchpad's scroll is told from a wheel's notches, a gesture at a time") {
    editor::ScrollSource source;
    CHECK_FALSE(source.touchpad(0, 1, 10));
    CHECK_FALSE(source.touchpad(0, -2, 10.1));
    CHECK(source.touchpad(0, 0.3f, 11));
    CHECK(source.touchpad(0, 1, 11.1)); // the same swipe
    CHECK(source.touchpad(2, 0, 12));
    CHECK_FALSE(source.touchpad(0, 1, 13)); // a wheel again
}
