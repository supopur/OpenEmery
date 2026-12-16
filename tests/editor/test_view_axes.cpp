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
