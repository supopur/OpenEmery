#include "oe/render/mesh_lod.hpp"
#include "oe/render/camera.hpp"
#include "oe/render/culling.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

using namespace oe;

TEST_CASE("the frustum of a camera keeps what is in front of it") {
    render::Camera cam;
    cam.pivot = {0, 0, 0};
    cam.look_along(0, 0); // looking towards +Y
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

    render::Camera cam;
    cam.look_along(0, 0);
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

TEST_CASE("mesh LOD sizes the largest instance including scale and depth") {
    render::GpuInstance batch[2];
    batch[0].rows[2][3] = -101;
    batch[1].rows[2][3] = -52;
    batch[1].rows[1][1] = 2;
    CHECK(render::projected_diameter({}, 1, Mat4{}, 100, batch) == doctest::Approx(8));
    batch[0].rows[2][3] = 0;
    CHECK(render::projected_diameter({}, 1, Mat4{}, 100, batch) > 10000);
}

TEST_CASE("mesh LOD appends reduced indices and leaves blended surfaces intact") {
    render::RenderMesh mesh;
    mesh.bounds = {{0, 0, 0}, {1, 1, 0}};
    mesh.materials.resize(2);
    mesh.materials[1].alpha = render::AlphaMode::Blend;
    for (unsigned y = 0; y <= 16; ++y) {
        for (unsigned x = 0; x <= 16; ++x) {
            render::Vertex v;
            v.position = {static_cast<float>(x) / 16, static_cast<float>(y) / 16, 0};
            mesh.vertices.push_back(v);
            const auto i = y * 17 + x;
            if (x && y) {
                mesh.indices.insert(mesh.indices.end(), {i - 18, i - 17, i, i, i - 1, i - 18});
            }
        }
    }
    mesh.submeshes = {{0, 768, 0}, {768, 768, 1}};
    std::vector<std::uint32_t> extra;
    for (unsigned cells : {8u, 4u}) {
        const auto first = mesh.indices.size() + extra.size();
        const auto lod = render::build_mesh_lod(mesh, cells, extra);
        REQUIRE(lod.size() == 2);
        CHECK(lod[0].first_index == first);
        CHECK(lod[0].index_count < 768);
        CHECK(lod[0].index_count > 0);
        CHECK(lod[1].first_index == 768);
        CHECK(lod[1].index_count == 768);
        CHECK(lod[1].material == 1);
    }
    for (auto i : extra) {
        CHECK(i < mesh.vertices.size());
    }
}
