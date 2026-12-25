#include "oe/drivers/ray_device.hpp"
#include "oe/render/ray_shared.h"

#include <doctest/doctest.h>

#include <array>
#include <cstdlib>
#include <vector>

// Needs a GPU with ray queries: set OE_TEST_RAY_DEVICE to run it.
TEST_CASE("native ray queries match the CPU tracer on an instanced, alpha-tested scene" *
          doctest::skip(std::getenv("OE_TEST_RAY_DEVICE") == nullptr)) {
    using namespace oe::render;
    std::string reason;
    const auto device = oe::drivers::make_ray_device({}, reason);
    REQUIRE_MESSAGE(device, reason);
    CAPTURE(device->name());
    RayPool pool(2);
    const auto cpu = make_cpu_ray_backend(pool);

    const std::array<oe::Vec3, 3> positions{{{-10, -10, 0}, {10, -10, 0}, {0, 10, 0}}};
    const std::array<std::uint32_t, 3> indices{0, 1, 2};
    std::array<RayFace, 1> faces{};
    faces[0].uv[0] = {0, 0};
    faces[0].uv[1] = {1, 0};
    faces[0].uv[2] = {0.5f, 1};
    faces[0].mask = 0;
    // The left half of the texture is there, the right half is cut out.
    std::vector<std::uint32_t> masks(OE_RAY_ALPHA_WORDS, 0);
    for (unsigned bit = 0; bit < OE_RAY_ALPHA_SIDE * OE_RAY_ALPHA_SIDE; ++bit) {
        if (bit % OE_RAY_ALPHA_SIDE < OE_RAY_ALPHA_SIDE / 2) masks[bit / 32] |= 1u << (bit % 32);
    }
    std::array<RayInstance, 3> scene{};
    scene[0].mesh = 1;
    scene[0].rows[2][3] = 10;
    scene[1].mesh = 2;
    scene[1].face_offset = 0;
    scene[1].rows[2][3] = 5;
    scene[2].mesh = 1;
    scene[2].mask = OE_RAY_MASK_DYNAMIC;
    scene[2].rows[0][3] = 40;
    scene[2].rows[2][3] = 8;

    // Enough rays for more than one submission, spread over the whole scene.
    std::vector<Ray> rays(65536 + 300);
    for (std::size_t i = 0; i < rays.size(); ++i) {
        Ray& r = rays[i];
        r.origin = {static_cast<float>(i % 613) / 10.0f - 10.0f,
                    static_cast<float>(i % 191) / 10.0f - 9.5f, 0.05f};
        r.direction = {0, 0, 1};
        r.range = i % 3 == 0 ? -20.0f : 20.0f;
        r.mask = i % 5 == 0 ? OE_RAY_MASK_STATIC : OE_RAY_MASK_STATIC | OE_RAY_MASK_DYNAMIC;
    }
    std::vector<RayHit> expected(rays.size()), hits(rays.size());
    const oe::Vec3 sun{0, 0, 1};
    for (RayBackend* backend : {cpu.get(), device.get()}) {
        REQUIRE(backend->set_alpha(faces, masks));
        REQUIRE(backend->set_mesh(1, {positions, indices, true}));
        REQUIRE(backend->set_mesh(2, {positions, indices, false}));
    }
    for (unsigned step = 0; step < 3; ++step) {
        CAPTURE(step);
        REQUIRE(cpu->set_scene(scene));
        REQUIRE_MESSAGE(device->set_scene(scene), device->error());
        REQUIRE(cpu->trace(rays, sun, expected));
        REQUIRE_MESSAGE(device->trace(rays, sun, hits), device->error());
        std::size_t different = 0;
        for (std::size_t i = 0; i < rays.size(); ++i) {
            // Rays along an edge may fall either way.
            if (!(hits[i] == expected[i])) ++different;
        }
        CHECK(different <= rays.size() / 500);
        // Move a caster, then change a mesh in place.
        scene[0].rows[0][3] += 7;
        if (step == 1) {
            const std::array<oe::Vec3, 3> moved{{{0, -10, 0}, {20, -10, 0}, {10, 10, 0}}};
            REQUIRE(cpu->set_mesh(1, {moved, indices, true}));
            REQUIRE(device->set_mesh(1, {moved, indices, true}));
        }
    }
}
