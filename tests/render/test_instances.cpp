#include "oe/render/camera.hpp"
#include "oe/render/culling.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

using namespace oe;

TEST_CASE("the frustum of a camera keeps what is in front of it") {
    render::OrbitCamera cam;
    cam.target = {0, 0, 0};
    cam.yaw = 0; // looking towards +Y
    cam.pitch = 0;
    cam.distance = 100;
    const Mat4 vp = render::operator*(cam.projection(1.0f), cam.view());
    const auto f = render::frustum_from(vp);
    CHECK(render::sphere_visible(f, {0, 0, 0}, 1));
    CHECK(render::sphere_visible(f, {0, 1e6f, 0}, 1));       // no far plane
    CHECK_FALSE(render::sphere_visible(f, {0, -200, 0}, 1)); // behind the camera
    CHECK_FALSE(render::sphere_visible(f, {500, 0, 0}, 1));  // far to the right
    CHECK(render::sphere_visible(f, {500, 0, 0}, 450));      // big enough to reach in
    CHECK_FALSE(render::sphere_visible(f, {0, 0, 300}, 1));  // above
}

TEST_CASE("culling groups visible instances by mesh") {
    render::InstanceSet set;
    const Aabb unit{{-1, -1, -1}, {1, 1, 1}};
    set.add(7, render::translation({0, 0, 0}), unit);
    set.add(3, render::translation({0, 10, 0}), unit, 40);
    set.add(7, render::translation({0, -500, 0}), unit); // behind
    const auto id = set.add(3, render::translation({5, 20, 0}), unit);
    set.add(7, render::translation({1, 5, 0}), unit);

    render::OrbitCamera cam;
    cam.pitch = 0;
    cam.distance = 100;
    const auto f = render::frustum_from(render::operator*(cam.projection(1.0f), cam.view()));
    render::DrawList list;
    set.cull(f, list);
    REQUIRE(list.ranges.size() == 2);
    CHECK(list.ranges[0].mesh == 3);
    CHECK(list.ranges[0].count == 2);
    CHECK(list.ranges[1].mesh == 7);
    CHECK(list.ranges[1].count == 2);
    CHECK(list.instances.size() == 4);
    CHECK(list.instances[0].bone_base == 40);
    CHECK(list.instances[0].rows[1][3] == 10);

    set.set_transform(id, render::translation({0, -900, 0}));
    set.cull(f, list);
    CHECK(list.ranges[0].count == 1);
    CHECK(set.size() == 5);
    CHECK(set.bounds().min.y == doctest::Approx(-900 - 1.7320508f));
}
