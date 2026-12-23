#include "oe/render/texture_streaming.hpp"

#include <doctest/doctest.h>

using namespace oe;

TEST_CASE("texture streaming: mip chain, texture size on a surface, wanted level") {
    model::Image image{4, 2, std::vector<std::uint8_t>(4 * 2 * 4, 200)};
    const model::Texture t = render::with_mips(image);
    CHECK(t.mip_levels == 3);
    REQUIRE(t.data.size() == (8 + 2 + 1) * 4);
    CHECK(t.data.back() == 200);
    CHECK(render::with_mips(model::Image{}).data.empty());

    // A 100 x 100 square that shows its texture 2 x 2 times: one repeat covers 50.
    render::RenderMesh mesh;
    for (const auto& [x, y] : {std::pair{0.0f, 0.0f}, {100.0f, 0.0f}, {100.0f, 100.0f}}) {
        render::Vertex v;
        v.position = {x, y, 0};
        v.uv = {x / 50, y / 50};
        mesh.vertices.push_back(v);
    }
    mesh.indices = {0, 1, 2};
    CHECK(render::texture_world_size(mesh, {0, 3, 0}) == doctest::Approx(50));
    CHECK(render::texture_world_size(mesh, {0, 0, 0}) == 0);

    CHECK(render::wanted_texture_level(4096, 5000) == 0);
    CHECK(render::wanted_texture_level(4096, 1024) == 2);
    CHECK(render::wanted_texture_level(4096, 1000) == 2);
    CHECK(render::wanted_texture_level(4096, 10) == 8); // 16 texels
    CHECK(render::wanted_texture_level(4096, 0) == 12);
}

TEST_CASE("translucency follows the cover UVs on a shared atlas") {
    model::Texture atlas{model::PixelFormat::Rgba8, 3, 1, {0, 0, 0, 255, 0, 0, 0, 128, 0, 0, 0, 0}};
    render::RenderMesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[0].uv = {0.1f, 0};
    mesh.vertices[1].uv = {-0.5f, 0};
    mesh.vertices[2].uv = {0.9f, 0};
    mesh.indices = {0, 0, 0, 1, 1, 1, 2, 2, 2};
    CHECK_FALSE(render::samples_translucency(mesh, {0, 3, 0}, atlas));
    CHECK(render::samples_translucency(mesh, {3, 3, 1}, atlas));
    CHECK_FALSE(render::samples_translucency(mesh, {6, 3, 2}, atlas));
    CHECK_FALSE(render::samples_translucency(mesh, {0, 9, 0}, atlas));
    atlas.data.pop_back();
    CHECK_FALSE(render::samples_translucency(mesh, {3, 3, 1}, atlas));
}
