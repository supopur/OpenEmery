#include "oe/render/mesh_lod.hpp"
#include "oe/render/pick_grid.hpp"
#include "oe/render/camera.hpp"
#include "oe/render/culling.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <cmath>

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

TEST_CASE("unchanged meshes leave the shadow cache alone and movement keeps surface state") {
    render::InstanceSet set;
    const auto id = set.add(3, Mat4{}, {{-1, -1, -1}, {1, 1, 1}}, 42);
    std::vector<Vec4> changes;
    REQUIRE(set.take_static_changes(changes));
    changes.clear();
    set.set_mesh(id, 3);
    REQUIRE(set.take_static_changes(changes));
    CHECK(changes.empty());
    set.set_mesh(id, 4);
    REQUIRE(set.take_static_changes(changes));
    CHECK(changes.size() == 1);

    set.set_burn(id, 0.5f, 0.75f);
    set.set_snow(id, 0.25f);
    set.set_transform(id, render::translation({10, 20, 30}));
    const auto moved = set.drawable(id);
    REQUIRE(moved);
    CHECK(moved->mesh == 4);
    CHECK(moved->gpu.rows[0][3] == 10);
    CHECK(moved->gpu.bone_base == 42);
    CHECK(moved->gpu.burn == 0.5f);
    CHECK(moved->gpu.heat == 0.75f);
    CHECK(moved->gpu.snow == 0.25f);
    set.set_burn_stage(id, 2);
    CHECK(set.drawable(id)->gpu.burn == 4.5f);
    set.replace_geometry(id, 8, {{-2, -2, -2}, {2, 2, 2}});
    CHECK(set.drawable(id)->gpu.rows[0][3] == 10);
    CHECK(set.drawable(id)->sphere.w > moved->sphere.w);
    set.set_burn(id, 0);
    CHECK(set.drawable(id)->gpu.burn == 4.0f);
    set.set_burn_stage(id, 0);
    CHECK(set.drawable(id)->gpu.burn == 0);
    CHECK(set.drawable(id)->gpu.heat == 0);

    // Heat alone leaves the char as it is.
    set.set_burn(id, 1.0f);
    set.set_heat(id, 2.0f);
    CHECK(set.drawable(id)->gpu.burn == 1.0f);
    CHECK(set.drawable(id)->gpu.heat == 1.0f);
    set.set_heat(id, 0);
    CHECK(set.drawable(id)->gpu.heat == 0);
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
    render::MeshLodData extra;
    for (unsigned cells : {8u, 4u}) {
        const auto first = mesh.indices.size() + extra.indices.size();
        const auto lod = render::build_mesh_lod(mesh, {cells, 1.0f}, extra);
        REQUIRE(lod.size() == 2);
        CHECK(lod[0].first_index == first);
        CHECK(lod[0].index_count < 768);
        CHECK(lod[0].index_count > 0);
        CHECK(lod[1].first_index == 768);
        CHECK(lod[1].index_count == 768);
        CHECK(lod[1].material == 1);
    }
    for (auto i : extra.indices) {
        CHECK(i < mesh.vertices.size() + extra.vertices.size());
    }
}

TEST_CASE("mesh LOD moves no corner by more than a cluster, whatever the bounds say") {
    render::RenderMesh mesh;
    mesh.bounds = {{0, 0, 0}, {1, 1, 0}}; // far too small for the vertices
    mesh.materials.resize(1);
    constexpr unsigned kSide = 41;
    for (unsigned y = 0; y < kSide; ++y) {
        for (unsigned x = 0; x < kSide; ++x) {
            render::Vertex v;
            v.position = {static_cast<float>(x) - 20, static_cast<float>(y) - 20, 0};
            mesh.vertices.push_back(v);
            const auto i = y * kSide + x;
            if (x && y) {
                mesh.indices.insert(mesh.indices.end(),
                                    {i - kSide - 1, i - kSide, i, i, i - 1, i - kSide - 1});
            }
        }
    }
    mesh.submeshes = {{0, static_cast<std::uint32_t>(mesh.indices.size()), 0}};
    render::MeshLodData extra;
    const auto lod = render::build_mesh_lod(mesh, {10, 1.0f}, extra);
    REQUIRE(lod.size() == 1);
    for (std::size_t i = 0; i + 2 < extra.indices.size(); i += 3) {
        const auto at = [&](std::uint32_t v) {
            return v < mesh.vertices.size() ? mesh.vertices[v].position
                                            : extra.vertices[v - mesh.vertices.size()].position;
        };
        const Vec3 a = at(extra.indices[i]), b = at(extra.indices[i + 1]);
        CHECK(std::hypot(b.x - a.x, b.y - a.y) < 3 * 4.0f * 1.42f); // a cluster is 4 wide
    }
}

TEST_CASE("mesh LOD never joins corners of different bones") {
    render::RenderMesh mesh;
    mesh.materials.resize(1);
    constexpr unsigned kSide = 33;
    for (std::uint8_t part = 0; part < 2; ++part) { // a body and a door, one on the other in this pose
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        for (unsigned y = 0; y < kSide; ++y) {
            for (unsigned x = 0; x < kSide; ++x) {
                render::Vertex v;
                v.position = {static_cast<float>(x), static_cast<float>(y), 0.1f * static_cast<float>(part)};
                mesh.vertices.push_back(v);
                render::SkinnedVertex skinned{};
                skinned.influence[0] = {v.position.x, v.position.y, v.position.z, 1};
                skinned.bones[0] = part;
                mesh.skinned_vertices.push_back(skinned);
                const auto i = base + y * kSide + x;
                if (x && y) {
                    mesh.indices.insert(mesh.indices.end(),
                                        {i - kSide - 1, i - kSide, i, i, i - 1, i - kSide - 1});
                }
            }
        }
    }
    mesh.submeshes = {{0, static_cast<std::uint32_t>(mesh.indices.size()), 0}};
    render::MeshLodData extra;
    const auto lod = render::build_mesh_lod(mesh, {8, 1.0f}, extra);
    REQUIRE(lod.size() == 1);
    CHECK(extra.vertices.empty());
    std::size_t of_door = 0;
    for (std::size_t i = 0; i + 2 < extra.indices.size(); i += 3) {
        const auto bone = [&](std::size_t k) { return mesh.skinned_vertices[extra.indices[k]].bones[0]; };
        CHECK(bone(i) == bone(i + 1));
        CHECK(bone(i) == bone(i + 2));
        of_door += bone(i);
    }
    CHECK(of_door > 0);
    CHECK(of_door < extra.indices.size() / 3);
}

TEST_CASE("mesh LOD keeps each face's own texture coordinates") {
    render::RenderMesh mesh;
    mesh.materials.resize(1);
    constexpr unsigned kSide = 33;
    for (unsigned face = 0; face < 2; ++face) { // two sheets close together, one atlas half each
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        for (unsigned y = 0; y < kSide; ++y) {
            for (unsigned x = 0; x < kSide; ++x) {
                render::Vertex v;
                v.position = {static_cast<float>(x), static_cast<float>(y), 0.1f * static_cast<float>(face)};
                v.normal = {0, 0, 1};
                v.uv = {face == 0 ? 0.1f : 0.9f, 0.5f};
                mesh.vertices.push_back(v);
                const auto i = base + y * kSide + x;
                if (x && y) {
                    mesh.indices.insert(mesh.indices.end(),
                                        {i - kSide - 1, i - kSide, i, i, i - 1, i - kSide - 1});
                }
            }
        }
    }
    mesh.submeshes = {{0, static_cast<std::uint32_t>(mesh.indices.size()), 0}};
    render::MeshLodData extra;
    const auto lod = render::build_mesh_lod(mesh, {8, 1.0f}, extra);
    REQUIRE(lod.size() == 1);
    const auto uv = [&](std::size_t k) {
        const auto i = extra.indices[k];
        return i < mesh.vertices.size() ? mesh.vertices[i].uv.x
                                        : extra.vertices[i - mesh.vertices.size()].uv.x;
    };
    for (std::size_t i = 0; i + 2 < extra.indices.size(); i += 3) {
        CHECK(uv(i) == uv(i + 1));
        CHECK(uv(i) == uv(i + 2));
    }
}

TEST_CASE("mesh LOD thins foliage and keeps about its leaf area") {
    render::RenderMesh mesh;
    mesh.bounds = {{0, 0, 0}, {40, 40, 1}};
    mesh.materials.resize(1);
    mesh.materials[0].alpha = render::AlphaMode::Test;
    for (unsigned leaf = 0; leaf < 1600; ++leaf) { // loose quads
        const auto x = static_cast<float>(leaf % 40), y = static_cast<float>(leaf / 40);
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        for (unsigned c = 0; c < 4; ++c) {
            render::Vertex v;
            v.position = {x + 0.5f * static_cast<float>(c & 1), y + 0.5f * static_cast<float>(c >> 1), 0};
            mesh.vertices.push_back(v);
        }
        mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base + 1, base + 3, base + 2});
    }
    mesh.submeshes = {{0, static_cast<std::uint32_t>(mesh.indices.size()), 0}};
    render::MeshLodData extra;
    const auto lod = render::build_mesh_lod(mesh, {64, 0.25f}, extra);
    REQUIRE(lod.size() == 1);
    CHECK(lod[0].index_count < mesh.indices.size() / 2);
    const auto at = [&](std::uint32_t i) {
        return i < mesh.vertices.size() ? mesh.vertices[i].position
                                        : extra.vertices[i - mesh.vertices.size()].position;
    };
    float area = 0;
    for (std::size_t i = lod[0].first_index - mesh.indices.size(); i + 2 < extra.indices.size(); i += 3) {
        const Vec3 a = at(extra.indices[i]), b = at(extra.indices[i + 1]), c = at(extra.indices[i + 2]);
        area += std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x)) * 0.5f;
    }
    CHECK(area > 1600 * 0.25f * 0.7f);
    CHECK(area < 1600 * 0.25f * 1.3f);
}

TEST_CASE("mesh LOD does not take an alpha-tested car body for foliage") {
    render::RenderMesh mesh;
    mesh.materials.resize(1);
    mesh.materials[0].alpha = render::AlphaMode::Test;
    for (unsigned panel = 0; panel < 1600; ++panel) { // touching quads that share no corners in the file
        const auto x = static_cast<float>(panel % 40), y = static_cast<float>(panel / 40);
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        for (unsigned c = 0; c < 4; ++c) {
            render::Vertex v;
            v.position = {x + static_cast<float>(c & 1), y + static_cast<float>(c >> 1), 0};
            mesh.vertices.push_back(v);
        }
        mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base + 1, base + 3, base + 2});
    }
    mesh.submeshes = {{0, static_cast<std::uint32_t>(mesh.indices.size()), 0}};
    render::MeshLodData extra;
    (void)render::build_mesh_lod(mesh, {12, 0.25f}, extra);
    for (const render::Vertex& v : extra.vertices) { // no enlarged pieces: only corners that are there
        CHECK(v.position.x == std::floor(v.position.x));
        CHECK(v.position.y == std::floor(v.position.y));
    }
}

TEST_CASE("mesh LOD splits a draw by size and drops what is too small to see") {
    render::DrawList list;
    list.instances.resize(4);
    const float distance[] = {10, 100, 1000, 100000};
    for (int i = 0; i < 4; ++i) {
        list.instances[static_cast<std::size_t>(i)].rows[2][3] = -distance[i];
    }
    render::DrawRange range{};
    range.mesh = 7;
    range.first = 0;
    range.count = 4;
    render::LodShape shape;
    shape.radius = 1;
    for (unsigned i = 0; i <= render::kMeshLods; ++i) {
        shape.level[i] = static_cast<std::uint8_t>(i);
    }
    const render::MeshLodThresholds limits{24, 48, 2};
    render::LodList out;
    render::split_by_lod(list, range, shape, Mat4{}, 1500, limits, -1, out);
    std::uint32_t drawn = 0;
    for (const auto& r : out.list.ranges) {
        CHECK(r.mesh == 7);
        drawn += r.count;
    }
    CHECK(drawn == 3); // the farthest is a fraction of a pixel
    CHECK(out.levels.size() == out.list.ranges.size());
    CHECK(out.levels.size() == 3);
    out.clear();
    shape.keep = true; // people
    render::split_by_lod(list, range, shape, Mat4{}, 1500, limits, -1, out);
    drawn = 0;
    for (const auto& r : out.list.ranges) {
        drawn += r.count;
    }
    CHECK(drawn == 4);
}

TEST_CASE("skeletons are posed less often the smaller they look and not at all out of view") {
    CHECK(render::pose_interval_ms(200) == 0);
    CHECK(render::pose_interval_ms(25) > 0);
    CHECK(render::pose_interval_ms(5) > render::pose_interval_ms(25));
    CHECK(std::isinf(render::pose_interval_ms(0)));
    render::ViewCut all; // no camera given: everything counts as seen
    CHECK(all.pixels({0, 0, 0}, 1) > 40);
}

TEST_CASE("picking grid covers overhangs and doors moving beyond their original cell") {
    render::PickGrid grid;
    const auto cell = grid.add(1, {{-10, -5, 0}, {10, 5, 100}});
    grid.add(2, {{3000, 0, 0}, {3100, 10, 100}});
    const auto candidates = [&](float x) {
        std::vector<std::size_t> hits;
        grid.visit({x, 0, 200}, {0, 0, -1}, 500, [&](auto id) { hits.push_back(id); });
        return hits;
    };
    CHECK(candidates(7) == std::vector<std::size_t>{1});
    CHECK(candidates(120).empty());
    grid.expand(cell, {{0, -10, 0}, {150, 10, 100}});
    CHECK(candidates(120) == std::vector<std::size_t>{1});
    CHECK(candidates(3000) == std::vector<std::size_t>{2});
}

TEST_CASE("mesh picking rejects gaps and measures depth on transformed triangles") {
    render::RenderMesh mesh;
    mesh.vertices.resize(6);
    mesh.vertices[0].position = {-3, -1, 0};
    mesh.vertices[1].position = {-1, -1, 0};
    mesh.vertices[2].position = {-2, 1, 0};
    mesh.vertices[3].position = {1, -1, 1};
    mesh.vertices[4].position = {3, -1, 1};
    mesh.vertices[5].position = {2, 1, 1};
    mesh.indices = {0, 1, 2, 3, 4, 5};
    mesh.bounds = render::compute_bounds(mesh.vertices);
    Mat3 rotation;
    rotation.m[0] = {0, -1, 0};
    rotation.m[1] = {1, 0, 0};
    const auto world = render::affine(rotation, {100, 200, 3});
    const auto hit = [&](float y, float limit) {
        return render::ray_mesh({100, y, 10}, {0, 0, -1}, mesh, world, limit);
    };
    CHECK(hit(200, 20) == 20);
    CHECK(hit(198, 20) == doctest::Approx(7));
    CHECK(hit(202, 20) == doctest::Approx(6));
    CHECK(hit(198, 5) == 5);
}

TEST_CASE("culling a wide, crowded set finds exactly what testing every instance does") {
    render::InstanceSet set;
    const Aabb unit{{-10, -10, -10}, {10, 10, 10}};
    std::uint32_t random = 12345;
    const auto next = [&](float range) {
        random = random * 1664525u + 1013904223u;
        return (static_cast<float>(random >> 8) / 16777216.0f - 0.5f) * range;
    };
    std::vector<render::InstanceSet::Id> ids;
    for (std::uint32_t i = 0; i < 5000; ++i) {
        const Aabb big{{-3000, -3000, -10}, {3000, 3000, 10}};
        ids.push_back(set.add(i % 17, render::translation({next(90000), next(90000), next(500)}),
                              i % 97 == 0 ? big : unit, 0,
                              i % 11 == 0 ? render::Mobility::Dynamic : render::Mobility::Static));
    }
    const auto check = [&] {
        for (int view = 0; view < 6; ++view) {
            render::Camera cam;
            cam.pivot = {next(80000), next(80000), 0};
            cam.look_along(next(6), 0.6f);
            cam.distance = 4000;
            const auto f = render::frustum_from(render::operator*(cam.projection(1.5f), cam.view()));
            std::size_t expected = 0;
            for (const auto id : ids) {
                const Vec4 s = set.sphere(id);
                expected += render::sphere_visible(f, {s.x, s.y, s.z}, s.w);
            }
            render::DrawList list;
            set.cull(f, list);
            CHECK(list.instances.size() == expected);
            for (std::size_t r = 1; r < list.ranges.size(); ++r) {
                CHECK(list.ranges[r - 1].mesh < list.ranges[r].mesh);
            }
        }
    };
    check();
    for (std::size_t i = 0; i < ids.size(); i += 3) { // across cells, and off the first extent
        set.set_transform(ids[i], render::translation({next(200000), next(200000), 0}));
    }
    check();
}

TEST_CASE("a parked instance is nowhere until it is back, with everything set on it") {
    render::InstanceSet set;
    const Aabb box{{-10, -10, -10}, {10, 10, 10}};
    const auto a = set.add(1, render::translation({0, 0, 0}), box);
    const auto b = set.add(2, render::translation({100, 0, 0}), box);
    std::vector<Vec4> changes;
    CHECK(set.take_static_changes(changes));
    changes.clear();
    const auto seen = [&] {
        std::vector<std::uint32_t> meshes;
        set.for_each({}, [&](std::uint32_t mesh, const render::GpuInstance&, const Vec4&) { meshes.push_back(mesh); });
        return meshes;
    };
    set.park(b);
    set.park(b);
    CHECK(set.parked(b));
    CHECK(set.take_static_changes(changes));
    CHECK(changes.size() == 1); // its shadow goes
    changes.clear();
    CHECK(seen() == std::vector<std::uint32_t>{1});
    CHECK_FALSE(set.drawable(b));
    CHECK_FALSE(set.pick({100, -100, 0}, {0, 1, 0}, 1000));
    set.set_transform(b, render::translation({5000, 0, 0}));
    set.set_burn(b, 0.5f);
    set.set_mobility(b, render::Mobility::Dynamic);
    set.set_visible(b, false);
    set.set_visible(b, true);
    set.set_casts_shadow(b, false);
    CHECK(set.take_static_changes(changes));
    CHECK(changes.empty());
    set.unpark(b, 7);
    CHECK_FALSE(set.parked(b));
    CHECK(seen() == std::vector<std::uint32_t>{1, 7});
    REQUIRE(set.drawable(b));
    CHECK(set.drawable(b)->gpu.burn == doctest::Approx(0.5f));
    set.set_mesh_light(b, false, 0);
    set.set_visible(b, true);
    CHECK_FALSE(set.drawable(b));
    set.set_visible(b, false);
    set.set_mesh_light(b, true, 3);
    CHECK_FALSE(set.drawable(b));
    set.set_visible(b, true);
    set.set_heat(b, 0.5f);
    REQUIRE(set.drawable(b));
    CHECK(set.drawable(b)->gpu.heat == doctest::Approx(6144.5f));
    set.set_mesh_light(b, true, 0);
    CHECK(set.drawable(b)->gpu.heat == doctest::Approx(0.5f));
    CHECK(set.sphere(b).x == doctest::Approx(5000));
    CHECK(set.size() == 2);
    CHECK(set.sphere(a).x == doctest::Approx(0));
}
