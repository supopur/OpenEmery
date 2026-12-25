#include "oe/render/math.hpp"
#include "oe/render/ray_lighting.hpp"
#include "oe/render/ray_shared.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

using namespace oe;
using namespace oe::render;

namespace {

// A horizontal rectangle facing up.
std::shared_ptr<const RaySourceModel> rectangle(float x0, float x1, float y0, float y1) {
    auto mesh = std::make_shared<RenderMesh>();
    for (const Vec3 p : {Vec3{x0, y0, 0}, Vec3{x1, y0, 0}, Vec3{x1, y1, 0}, Vec3{x0, y1, 0}}) {
        Vertex v{};
        v.position = p;
        mesh->vertices.push_back(v);
    }
    mesh->indices = {0, 1, 2, 0, 2, 3};
    mesh->submeshes.push_back({0, 6, 0});
    mesh->materials.emplace_back();
    mesh->bounds = {{x0, y0, 0}, {x1, y1, 0}};
    return make_ray_model(std::move(mesh));
}

// A camera 100 above a floor looking down, the sun at 45 degrees towards +x and, above the
// camera, a moving roof that shades the half of the floor with x > 0.
void shaded_floor(RayInput& in, RayMode mode) {
    in.settings.mode = mode;
    in.settings.sky_occlusion = false;
    in.view = translation({0, 0, -100});
    in.projection = perspective_reverse_z(1.0f, 1.0f, 0.1f);
    in.eye = {0, 0, 100};
    in.has_sun = true;
    in.sun = normalize({1, 0, 1});
    in.direct = {1, 1, 1};
    in.ambient = {0.2f, 0.2f, 0.2f};
    RayInstanceInput ground;
    ground.model = rectangle(-500, 500, -500, 500);
    ground.rows[0][0] = ground.rows[1][1] = ground.rows[2][2] = 1;
    ground.id = 1;
    in.instances.push_back(ground);
    RayInstanceInput roof = ground;
    roof.model = rectangle(200, 400, -500, 500);
    roof.rows[2][3] = 200;
    roof.id = 2;
    roof.dynamic = true;
    in.instances.push_back(roof);
}

std::uint8_t sun_blocked(const RayOutput& out, unsigned x, unsigned y) {
    return out.pixels.at(std::size_t{4} * (std::size_t{y} * out.stats.width + x) + 3);
}

// Fails every scene, as a lost device would.
class BrokenBackend final : public RayBackend {
  public:
    std::string name() const override { return "broken"; }
    bool set_mesh(std::uint32_t, const RayMeshData&) override { return true; }
    void remove_mesh(std::uint32_t) override {}
    bool set_alpha(std::span<const RayFace>, std::span<const std::uint32_t>) override { return true; }
    bool set_scene(std::span<const RayInstance>) override { return false; }
    bool trace(std::span<const Ray>, Vec3, std::span<RayHit>) override { return false; }
    const std::string& error() const override { return error_; }

  private:
    std::string error_ = "device lost";
};

} // namespace

TEST_CASE("the CPU tracer handles instances, masks, sun tests and alpha tests") {
    RayPool pool(2);
    const auto backend = make_cpu_ray_backend(pool);
    const std::array<Vec3, 3> positions{{{-10, -10, 0}, {10, -10, 0}, {0, 10, 0}}};
    const std::array<std::uint32_t, 3> indices{0, 1, 2};
    REQUIRE(backend->set_mesh(1, {positions, indices, true}));
    REQUIRE(backend->set_mesh(2, {positions, indices, false}));
    std::array<RayInstance, 2> scene{};
    scene[0].mesh = 1;
    scene[0].rows[2][3] = 10;
    scene[1].mesh = 1;
    scene[1].mask = OE_RAY_MASK_DYNAMIC;
    scene[1].rows[2][3] = 5;
    REQUIRE(backend->set_scene(scene));
    std::array<Ray, 4> rays{};
    for (Ray& r : rays) r = {{}, OE_RAY_MASK_STATIC | OE_RAY_MASK_DYNAMIC, {0, 0, 1}, 20};
    rays[1].mask = OE_RAY_MASK_STATIC;
    rays[2].range = 4;
    rays[3].range = -20;
    std::array<RayHit, 4> hits{};
    REQUIRE(backend->trace(rays, {0, 0, 1}, hits));
    CHECK(hits[0].index() == 1); // the nearer one
    CHECK(hits[1].index() == 0); // the mask skips it
    CHECK_FALSE(hits[2].valid());
    CHECK(hits[3].shadowed()); // the other one is above the hit

    // The second mesh is a cut-out: nothing of it is there until its mask says so.
    std::array<RayFace, 1> faces{};
    faces[0].uv[0] = faces[0].uv[1] = faces[0].uv[2] = {0.5f, 0.5f};
    faces[0].mask = 0;
    std::vector<std::uint32_t> masks(OE_RAY_ALPHA_WORDS, 0);
    scene[0].mesh = 2;
    scene[0].face_offset = 0;
    REQUIRE(backend->set_alpha(faces, masks));
    REQUIRE(backend->set_scene(std::span<const RayInstance>(scene.data(), 1)));
    REQUIRE(backend->trace(rays, {0, 0, 1}, hits));
    CHECK_FALSE(hits[0].valid());
    std::fill(masks.begin(), masks.end(), 0xffffffffu);
    REQUIRE(backend->set_alpha(faces, masks));
    REQUIRE(backend->set_scene(std::span<const RayInstance>(scene.data(), 1)));
    REQUIRE(backend->trace(rays, {0, 0, 1}, hits));
    CHECK(hits[0].valid());

    REQUIRE(backend->set_scene({}));
    REQUIRE(backend->trace(rays, {0, 0, 1}, hits));
    CHECK_FALSE(hits[0].valid());
}

TEST_CASE("traced lighting shades the floor and drops the shadow of what moved on") {
    RayPool pool(2);
    RayTracer tracer(make_cpu_ray_backend(pool), RayBackendKind::Cpu, pool);
    RayInput in;
    shaded_floor(in, RayMode::Cpu);
    in.settings.shadows = true;
    RayOutput out;
    REQUIRE(tracer.trace(in, out));
    REQUIRE(out.stats.width == out.stats.height);
    REQUIRE(out.pixels.size() == std::size_t{out.stats.width} * out.stats.height * 4 * kRayPlanes);
    const unsigned w = out.stats.width, middle = out.stats.height / 2;
    CHECK(sun_blocked(out, w * 3 / 4, middle) == 255);
    CHECK(sun_blocked(out, w / 4, middle) == 0);
    REQUIRE(out.movers.size() == 1);
    CHECK(out.movers[0].id == 2);
    // A second update reuses everything and averages the bounce.
    REQUIRE(tracer.trace(in, out));
    CHECK(sun_blocked(out, w * 3 / 4, middle) == 255);
    const std::array<std::uint8_t, 1> moved{1};
    CHECK(ray_drop_moved(out, moved));
    CHECK(sun_blocked(out, w * 3 / 4, middle) == 0);
    CHECK_FALSE(ray_drop_moved(out, moved));
}

TEST_CASE("a moved, turned or removed instance counts as moved") {
    InstanceSet instances;
    const auto id = instances.add(1, Mat4{}, {{-1, -1, -1}, {1, 1, 1}});
    RayMover mover;
    mover.id = id;
    mover.rows[0][0] = mover.rows[1][1] = mover.rows[2][2] = 1;
    CHECK_FALSE(ray_mover_moved(mover, instances));
    instances.set_transform(id, translation({200, 0, 0}));
    CHECK(ray_mover_moved(mover, instances));
    instances.set_transform(id, Mat4{});
    instances.set_visible(id, false);
    CHECK(ray_mover_moved(mover, instances));
}

TEST_CASE("changed vertices keep the model's identity and raise its version") {
    RayRegistry registry;
    registry.set(3, rectangle(0, 1, 0, 1));
    const auto before = registry.find(3);
    registry.update_vertices(3, before->mesh->vertices);
    const auto after = registry.find(3);
    CHECK(after->uid == before->uid);
    CHECK(after->version == before->version + 1);
    CHECK(registry.find(4) == nullptr);
}

TEST_CASE("the ray worker falls back to the CPU and says why") {
    for (const bool made : {false, true}) {
        CAPTURE(made);
        RayWorker worker([made](std::string& reason) -> std::unique_ptr<RayBackend> {
            if (made) return std::make_unique<BrokenBackend>();
            reason = "no such GPU";
            return nullptr;
        });
        REQUIRE(worker.idle());
        shaded_floor(worker.input(), RayMode::Gpu);
        worker.submit();
        RayOutput out;
        REQUIRE(worker.take(out, true));
        CHECK(out.stats.backend == RayBackendKind::Cpu);
        CHECK(out.stats.reason == (made ? "device lost" : "no such GPU"));
        CHECK_FALSE(out.pixels.empty());
        CHECK(worker.idle());
        CHECK_FALSE(worker.take(out, true));
    }
}
