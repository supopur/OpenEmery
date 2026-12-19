#include "oe/render/instances.hpp"
#include "oe/render/overlays.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <limits>

using namespace oe;

namespace {

// A square of two triangles, size s, at (x, y).
model::Mesh square(float x, float y, float s) {
    model::Mesh m;
    m.materials.resize(1);
    m.vertices = {{{x, y, 0}, {0, 0, 1}, {0, 0}},
                  {{x + s, y, 0}, {0, 0, 1}, {1, 0}},
                  {{x + s, y + s, 0}, {0, 0, 1}, {1, 1}},
                  {{x, y + s, 0}, {0, 0, 1}, {0, 1}}};
    m.triangles = {{{0, 1, 2}, 0}, {{0, 2, 3}, 0}};
    return m;
}

} // namespace

TEST_CASE("overlays are batched by layer, texture and cell") {
    render::OverlayBatcher b(1000);
    for (int i = 0; i < 100; ++i) {
        b.add(square(static_cast<float>(i % 10) * 20, static_cast<float>(i / 10) * 20, 10), {}, 7, 1);
    }
    b.add(square(10, 10, 10), {}, 8, 1);          // another texture
    b.add(square(10, 10, 10), {}, 7, 0);          // another layer
    b.add(square(1500, 10, 10), {0, 0, 5}, 7, 1); // another cell
    const auto batches = b.build();
    CHECK(batches.size() == 4);
    CHECK(b.pieces() == 103);
    CHECK(b.triangles() == 206);
    std::size_t biggest = 0;
    for (const auto& m : batches) {
        REQUIRE(m.materials.size() == 1);
        CHECK(m.materials[0].alpha == render::AlphaMode::Blend);
        REQUIRE(m.submeshes.size() == 1);
        CHECK(m.submeshes[0].index_count == m.indices.size());
        biggest = std::max(biggest, m.indices.size());
        if (m.bounds.min.x >= 1500) {
            CHECK(m.bounds.min.z == 5); // moved by the offset
        }
    }
    CHECK(biggest == 100 * 6);
    // Layers come out in order, lower first.
    CHECK(batches.front().materials[0].layer == 0);
}

TEST_CASE("overlay vertex colors keep alpha and swap red and blue") {
    model::Mesh m = square(0, 0, 1);
    m.vertex_colors = {0x80112233, 0x00112233, 0xff112233, 0xff112233};
    render::OverlayBatcher b;
    b.add(m, {}, 1, 0, 4);
    const auto batches = b.build();
    REQUIRE(batches.size() == 1);
    const auto& v = batches[0].vertices;
    REQUIRE(v.size() == 6);
    CHECK(v[0].color == 0x80332211u); // bytes R G B A = 11 22 33 80
    CHECK(v[1].color == 0x00332211u);
    CHECK(v[2].uv.x == 4); // uv scaled
}

TEST_CASE("broken overlay triangles are skipped") {
    model::Mesh m = square(0, 0, 1);
    m.triangles.push_back({{0, 1, 9}, 0}); // index out of range
    m.vertices[3].position.x = std::numeric_limits<float>::quiet_NaN();
    render::OverlayBatcher b;
    b.add(m, {}, 1, 0);
    CHECK(b.triangles() == 1);
    b.add(model::Mesh{}, {}, 1, 0);
    CHECK(b.pieces() == 1);
}

TEST_CASE("replacing an edited overlay reuses its instance with new culling bounds") {
    render::InstanceSet set;
    auto id = set.add(3, Mat4{}, {{0, 0, 0}, {2, 2, 0}});
    set.set_visible(id, false);
    Mat4 world;
    world.m[0][3] = 50;
    set.replace_geometry(id, 4, {{100, 0, 0}, {110, 0, 0}}, world);
    set.set_visible(id, true);
    auto drawn = set.drawable(id);
    REQUIRE(drawn.has_value());
    CHECK(drawn->mesh == 4);
    CHECK(drawn->sphere.x == 155);
    CHECK(drawn->sphere.w == 5);
    CHECK(set.size() == 1);
}
