#include "oe/drivers/renderer.hpp"
#include "oe/render/lights.hpp"

#include <doctest/doctest.h>

#include <cstdlib>

// Opt in on machines with a GPU backend. Exercise actual colour resolves, both surface
// pipeline sets, and a mesh uploaded only once across several changes of sample count.
TEST_CASE("renderer: live MSAA changes preserve the scene and restore identical edges" *
          doctest::skip(std::getenv("OE_TEST_GPU") == nullptr)) {
    using namespace oe;
    drivers::RendererConfig config;
    config.window = false;
    // Establish the backend's supported count independently of the live setter.
    config.msaa_samples = 4;
    const auto supported = [&] {
        auto startup = drivers::Renderer::create(config);
        REQUIRE(startup.ok());
        return (*startup)->msaa_samples();
    }();
    REQUIRE_MESSAGE(supported > 1, "This GPU cannot exercise a multisample transition");
    config.msaa_samples = 1;
    auto renderer = drivers::Renderer::create(config);
    REQUIRE_MESSAGE(renderer.ok(), renderer.error().message);
    auto& gpu = **renderer;
    render::RenderMesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[0].position = {-0.9f, -0.8f, 0.5f};
    mesh.vertices[1].position = {0.8f, -0.7f, 0.5f};
    mesh.vertices[2].position = {0.2f, 0.9f, 0.5f};
    for (auto& vertex : mesh.vertices) vertex.normal = {0, 0, 1};
    mesh.indices = {0, 1, 2};
    mesh.submeshes.push_back({0, 3, 0});
    mesh.materials.emplace_back().unlit = true;
    mesh.bounds = render::compute_bounds(mesh.vertices);
    auto id = gpu.create_mesh(mesh);
    REQUIRE(id.ok());
    render::DrawList list;
    list.add(*id, {});
    render::FrameParams frame;
    frame.eye = {0, 0, 2};
    frame.background = {0, 0, 0};
    for (bool full : {false, true}) {
        frame.photographic = full;
        const auto first = gpu.draw_to_image(frame, list, 96, 64);
        REQUIRE(first.ok());
        REQUIRE(first->rgba[4 * (96 * 32 + 48)] > first->rgba[0]);
        for (auto count : {4u, 8u, 2u, 1u, 1u}) {
            CAPTURE(count);
            CAPTURE(full);
            auto result = gpu.set_msaa_samples(count);
            REQUIRE_MESSAGE(result.ok(), result.error().message);
            CHECK(gpu.msaa_samples() <= count);
            if (count == 4) REQUIRE(gpu.msaa_samples() == supported);
            if (count == 1) REQUIRE(gpu.msaa_samples() == 1);
            const auto image = gpu.draw_to_image(frame, list, 96, 64);
            REQUIRE(image.ok());
            CHECK(gpu.stats().triangles == 1);
            if (gpu.msaa_samples() == 1) {
                CHECK(image->rgba == first->rgba);
            } else {
                CHECK(image->rgba != first->rgba);
            }
        }
    }
}

// More than one workgroup batch and a partial last tile in both directions. The readback
// must count even the lights that did not fit into the shading list.
TEST_CASE("renderer: clustered lights count overflow across batches after switching MSAA" *
          doctest::skip(std::getenv("OE_TEST_GPU") == nullptr)) {
    using namespace oe;
    drivers::RendererConfig config;
    config.window = false;
    auto renderer = drivers::Renderer::create(config);
    REQUIRE_MESSAGE(renderer.ok(), renderer.error().message);
    auto& gpu = **renderer;
    std::vector<model::Light> lamps(1);
    auto& lamp = lamps.front();
    lamp.group = model::LightGroup::Blue;
    lamp.position = {0, 0, 5};
    lamp.polygons.emplace_back().color = {255, 0, 0, 255};
    lamp.polygons.back().points = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    render::LightLibrary library;
    const render::PlacedLights placed{&lamps, Mat4{}};
    const auto set = library.add({&placed, 1}, {{-1, -1, 0}, {1, 1, 5}},
                                 [](auto, const auto&) -> const model::Image* { return nullptr; });
    REQUIRE(set);
    render::LightFrameBuilder builder;
    builder.begin(library, nullptr, 0, 0, false);
    render::LightSwitches on;
    on.groups = static_cast<std::uint16_t>(1u << static_cast<unsigned>(lamp.group));
    for (unsigned i = 0; i < 513; ++i) builder.add(*set, Mat4{}, on);
    render::FrameParams frame;
    frame.object_lights = &builder.end(render::kLightAllParts, true);
    REQUIRE(frame.object_lights->surface_lights.size() == 513);
    REQUIRE(gpu.draw_and_wait(frame, {}, 97, 65));
    REQUIRE(gpu.set_msaa_samples(1));
    REQUIRE(gpu.draw_and_wait(frame, {}, 97, 65));
    (void)gpu.cluster_stats(); // asynchronous download
    REQUIRE(gpu.draw_and_wait(frame, {}, 97, 65));
    const auto stats = gpu.cluster_stats();
    CHECK(stats.most == 513);
    CHECK(stats.full > 0);
    CHECK(stats.capacity == 64);

    render::RenderMesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[0].position = {-1, -1, 0.5f};
    mesh.vertices[1].position = {1, -1, 0.5f};
    mesh.vertices[2].position = {0, 1, 0.5f};
    for (auto& vertex : mesh.vertices) vertex.normal = {0, 0, 1};
    mesh.indices = {0, 1, 2};
    mesh.submeshes.push_back({0, 3, 0});
    mesh.materials.emplace_back();
    mesh.bounds = render::compute_bounds(mesh.vertices);
    auto id = gpu.create_mesh(mesh);
    REQUIRE(id.ok());
    render::DrawList list;
    list.add(*id, {});
    frame.eye = {0, 0, 2};
    frame.photographic = true;
    const auto lit = gpu.draw_to_image(frame, list, 97, 65);
    REQUIRE(lit.ok());
    frame.object_lights = nullptr;
    const auto unlit = gpu.draw_to_image(frame, list, 97, 65);
    REQUIRE(unlit.ok());
    const auto center = 4 * (97 * 32 + 48);
    CHECK(lit->rgba[center] > unlit->rgba[center]);
}
