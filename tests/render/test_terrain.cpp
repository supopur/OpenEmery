#include "oe/render/mesh.hpp"
#include "oe/render/terrain.hpp"
#include "oe/render/texture_decode.hpp"

#include <doctest/doctest.h>

using namespace oe;

TEST_CASE("terrain chunks run from +Y down, columns from -X") {
    model::Heightfield f;
    f.width = 5;
    f.height = 5;
    f.spacing = 10;
    f.origin = {-20, -20};
    for (std::uint32_t r = 0; r < 5; ++r) {
        for (std::uint32_t c = 0; c < 5; ++c) {
            f.heights.push_back(static_cast<float>(r * 100 + c));
        }
    }
    auto chunks = render::build_terrain(f, {2, 2});
    REQUIRE(chunks.has_value());
    REQUIRE(chunks->size() == 4);
    const std::uint8_t dirty[] = {0, 1, 0, 0};
    const auto partial = render::build_terrain(f, {2, 2}, dirty);
    REQUIRE(partial);
    CHECK(partial->front().vertices.empty());
    REQUIRE(partial->at(1).vertices.size() == 9);
    CHECK(partial->at(1).vertices[0].normal == chunks->at(1).vertices[0].normal);
    CHECK_FALSE(render::build_terrain(f, {1, 1}, dirty));
    for (const auto& c : *chunks) {
        CHECK(c.ground);
        CHECK(c.vertices.size() == 9);
        CHECK(c.submeshes.size() == 1);
        CHECK(c.materials.size() == 1);
    }
    // Chunk 0 is the -X, +Y quarter; texture row 0 (v = 0) lies at its +Y edge.
    const auto* mesh = &(*chunks)[0];
    const auto& sm = mesh->submeshes[0];
    CHECK(sm.material == 0);
    CHECK(mesh->bounds.max.x == 0);
    CHECK(mesh->bounds.min.y == 0);
    bool found = false;
    for (std::uint32_t i = sm.first_index; i < sm.first_index + sm.index_count; ++i) {
        const auto& v = mesh->vertices[mesh->indices[i]];
        CHECK(v.position.x <= 0);
        CHECK(v.position.y >= 0);
        if (v.position.x == -20 && v.position.y == 20) {
            found = true;
            CHECK(v.uv.x == 0);
            CHECK(v.uv.y == 0);
            CHECK(v.position.z == 400); // row 4, column 0
        }
        if (v.position.x == 0 && v.position.y == 0) {
            CHECK(v.uv.x == 1);
            CHECK(v.uv.y == 1);
        }
    }
    CHECK(found);
    CHECK((*chunks)[1].bounds.min.x == 0); // +X neighbour
    CHECK((*chunks)[2].bounds.max.y == 0); // -Y neighbour
    CHECK_FALSE(render::build_terrain(f, {3, 3}).has_value());

    CHECK(*render::terrain_height(f, -20, -20) == 0);
    CHECK(*render::terrain_height(f, -15, -20) == doctest::Approx(0.5));
    CHECK(*render::terrain_height(f, -20, -15) == doctest::Approx(50));
    CHECK_FALSE(render::terrain_height(f, 30, 0).has_value());
}

TEST_CASE("render meshes group triangles by material") {
    model::Mesh m;
    m.materials.resize(2);
    m.vertices.resize(4);
    m.vertices[3].position = {1, 2, 3};
    m.triangles = {{{0, 1, 2}, 1}, {{1, 2, 3}, 0}, {{0, 2, 3}, 1}, {{0, 1, 9}, 0}};
    m.vertex_colors = {0x80112233, 0, 0, 0};
    const auto r = render::build_render_mesh(m);
    REQUIRE(r.submeshes.size() == 2);
    CHECK(r.submeshes[0].material == 0);
    CHECK(r.submeshes[0].index_count == 3); // the triangle with vertex 9 is dropped
    CHECK(r.submeshes[1].material == 1);
    CHECK(r.submeshes[1].index_count == 6);
    CHECK(r.vertices[0].color == 0x80332211); // ARGB to bytes R G B A
    CHECK(r.bounds.max.z == 3);
}

TEST_CASE("BC blocks decode to RGBA") {
    model::Texture t;
    t.format = model::PixelFormat::Bc1;
    t.width = 4;
    t.height = 4;
    // c0 = pure red (0xf800), c1 = pure blue (0x001f), c0 > c1: four-colour mode.
    // Indices: first row 0 1 2 3, rest 0.
    t.data = std::vector<std::uint8_t>{0x00, 0xf8, 0x1f, 0x00, 0b11100100, 0, 0, 0};
    auto img = render::decode_texture(t);
    REQUIRE(img.valid());
    auto px = [&](int i) {
        return std::vector<std::uint8_t>(img.rgba.begin() + i * 4, img.rgba.begin() + i * 4 + 4);
    };
    CHECK(px(0) == std::vector<std::uint8_t>{255, 0, 0, 255});
    CHECK(px(1) == std::vector<std::uint8_t>{0, 0, 255, 255});
    CHECK(px(2) == std::vector<std::uint8_t>{170, 0, 85, 255});
    CHECK(px(5) == std::vector<std::uint8_t>{255, 0, 0, 255});

    // Three-colour mode: index 3 is transparent.
    t.data = std::vector<std::uint8_t>{0x1f, 0x00, 0x00, 0xf8, 0b11000000, 0, 0, 0};
    CHECK(render::decode_texture(t).rgba[3 * 4 + 3] == 0);

    // BC3: alpha endpoints 255 and 0, all pixels index 1 (= 0).
    t.format = model::PixelFormat::Bc3;
    t.data = std::vector<std::uint8_t>{255, 0, 0x49, 0x92, 0x24, 0x49, 0x92, 0x24, 0x00, 0xf8, 0x00, 0xf8, 0, 0, 0, 0};
    img = render::decode_texture(t);
    CHECK(img.rgba[3] == 0);
    CHECK(img.rgba[0] == 255);

    t.data.edit().resize(3);
    CHECK(render::decode_texture(t).width == 0);
}

TEST_CASE("skinned vertices keep the four strongest influences") {
    model::Mesh m;
    m.bones.resize(6);
    m.vertices.resize(2);
    m.vertices[1].position = {7, 8, 9};
    m.vertices[1].normal = {0, 0, 1};
    m.skin.resize(2);
    for (std::uint32_t b = 0; b < 6; ++b) {
        m.skin[0].push_back({b, static_cast<float>(b + 1), {static_cast<float>(b), 0, 0}, {0, 1, 0}});
    }
    m.skin[0].push_back({99, 50, {}, {}}); // invalid bone: dropped
    std::size_t truncated = 0;
    const auto v = render::build_skinned_vertices(m, &truncated);
    REQUIRE(v.size() == 2);
    CHECK(truncated == 1);
    CHECK(v[0].bones[0] == 5);
    CHECK(v[0].bones[3] == 2);
    CHECK(v[0].influence[0].x == 5);
    CHECK(v[0].influence[0].w == doctest::Approx(6.0f / 18.0f));
    CHECK(v[0].influence[0].w + v[0].influence[1].w + v[0].influence[2].w + v[0].influence[3].w ==
          doctest::Approx(1));
    // No influences: model-space position with weight 0.
    CHECK(v[1].influence[0].x == 7);
    CHECK(v[1].influence[0].w == 0);
    CHECK(v[1].normal[0].z == 1);
}
