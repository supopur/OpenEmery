#include "oe/model/map.hpp"
#include "oe/render/ground_paint.hpp"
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
    CHECK_FALSE(render::build_render_mesh(square(0, 0, 10)).ground);
    CHECK(batches.size() == 4);
    CHECK(b.pieces() == 103);
    CHECK(b.triangles() == 206);
    std::size_t biggest = 0;
    for (const auto& m : batches) {
        CHECK(m.ground);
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

TEST_CASE("replacement ground binds an albedo and rejects invalid texture projection") {
    const auto simple = render::read_ground_material("albedo='Materials/brick.jpg'");
    REQUIRE(simple);
    CHECK(simple->albedo == "Materials/brick.jpg");
    CHECK(simple->period == 0);
    CHECK(simple->opacity == 1);
    for (const char* invalid : {"period=0", "period=nan", "degrees=inf", "opacity=-1", "opacity=1.2",
                                "period='64'", "tile=10", "conform=1"}) {
        CHECK_FALSE(render::read_ground_material(std::string("albedo='a'\n") + invalid));
    }
    CHECK_FALSE(render::read_ground_material("period=64"));
    CHECK_FALSE(render::read_ground_material(std::string(16385, ' ')));
}

TEST_CASE("replacement paving stays aligned between cells and preserves polygon edge coverage") {
    auto mat = render::read_ground_material("albedo='tile'\nperiod=4\ndegrees=90\nopacity=0.5");
    REQUIRE(mat);
    render::OverlayBatcher b(4);
    auto m = square(0, 0, 4);
    m.vertex_colors.assign(4, 0x80112233u);
    b.add(m, {}, 3, 1, 123, &*mat);
    b.add(m, {4, 0, 0}, 3, 1, 456, &*mat);
    const auto batches = b.build();
    REQUIRE(batches.size() == 2);
    for (const auto& batch : batches) {
        CHECK(batch.materials[0].layer == 1);
        CHECK(batch.materials[0].texture == 3);
        for (const auto& v : batch.vertices) {
            CHECK(v.color == 0x40ffffffu);
            // Up to whole repeats, which are dropped for precision.
            CHECK(std::abs(std::remainder(v.uv.x - v.position.y / 4, 1.0f)) < 1e-5f);
            CHECK(std::abs(std::remainder(v.uv.y - v.position.x / 4, 1.0f)) < 1e-5f);
        }
    }
}

TEST_CASE("conforming ground covers a sloped heightfield once and retains projected UVs") {
    const auto mat = render::read_ground_material("albedo='rocks'\nperiod=2\nconform=true");
    REQUIRE(mat);
    model::Heightfield h{3, 3, 1, {0, 0}, {0, 0, 0, 0, 4, 0, 0, 0, 0}};
    render::OverlayBatcher b;
    b.add(square(0, 0, 2), {}, 3, 1, 1, &*mat, &h);
    const auto batches = b.build();
    REQUIRE(batches.size() == 1);
    const auto& mesh = batches[0];
    REQUIRE(mesh.indices.size() == 24);
    bool peak = false;
    for (const auto& v : mesh.vertices) {
        const auto p = v.position;
        CHECK(v.uv.x == p.x / 2);
        CHECK(v.uv.y == -p.y / 2);
        const bool center = p.x == 1 && p.y == 1;
        CHECK(p.z == (center ? 4 : 0));
        peak |= center;
    }
    CHECK(peak);
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto a = mesh.vertices[mesh.indices[i]].position;
        const auto c = mesh.vertices[mesh.indices[i + 1]].position;
        const auto d = mesh.vertices[mesh.indices[i + 2]].position;
        CHECK((c.x - a.x) * (d.y - a.y) - (d.x - a.x) * (c.y - a.y) == 1);
    }
}

TEST_CASE("conforming a flat field moves the original triangles without subdividing them") {
    const auto mat = render::read_ground_material("albedo='rocks'\nconform=true");
    REQUIRE(mat);
    model::Heightfield h{4, 4, 1, {0, 0}, std::vector<float>(16, 5)};
    render::OverlayBatcher b;
    b.add(square(0, 0, 3), {}, 3, 1, 1, &*mat, &h);
    const auto batches = b.build();
    REQUIRE(batches.size() == 1);
    CHECK(batches[0].indices.size() == 6);
    for (const auto& v : batches[0].vertices) CHECK(v.position.z == 5);
}

TEST_CASE("conforming ground keeps its authored lift and takes the slope's normal") {
    const auto mat = render::read_ground_material("albedo='rocks'\nconform=true");
    REQUIRE(mat);
    // A ramp rising one unit per unit of x.
    model::Heightfield h{3, 3, 1, {0, 0}, {0, 1, 2, 0, 1, 2, 0, 1, 2}};
    auto m = square(0, 0, 2);
    for (auto& v : m.vertices) v.position.z = v.position.x + 0.5f;
    render::OverlayBatcher b;
    b.add(m, {}, 3, 1, 1, &*mat, &h);
    const auto batches = b.build();
    REQUIRE(batches.size() == 1);
    for (const auto& v : batches[0].vertices) {
        CHECK(v.position.z == doctest::Approx(v.position.x + 0.5f));
        CHECK(v.normal.x == doctest::Approx(-std::sqrt(0.5f)));
        CHECK(v.normal.z == doctest::Approx(std::sqrt(0.5f)));
    }
    CHECK(b.unconformed() == 0);
}

TEST_CASE("conforming ground follows the terrain's edge off the map and counts what is too large") {
    const auto mat = render::read_ground_material("albedo='rocks'\nconform=true");
    REQUIRE(mat);
    model::Heightfield h{3, 3, 1, {0, 0}, {0, 0, 7, 0, 0, 7, 0, 0, 7}};
    render::OverlayBatcher b;
    b.add(square(1, 0, 3), {}, 3, 1, 1, &*mat, &h);
    CHECK(b.unconformed() == 0);
    const auto batches = b.build();
    for (const auto& v : batches[0].vertices) {
        if (v.position.x >= 2) CHECK(v.position.z == doctest::Approx(7));
    }
    b.add(square(0, 0, 500), {}, 3, 1, 1, &*mat, &h);
    CHECK(b.unconformed() == 2);
}

TEST_CASE("overlays that cover are kept apart from faded ones") {
    render::OverlayBatcher b;
    render::GroundMaterial ground;
    ground.solid = true;
    model::Mesh faded = square(0, 0, 10);
    faded.vertex_colors = {0xffffffff, 0xffffffff, 0xffffffff, 0x00ffffff}; // the second triangle fades
    b.add(faded, {}, 3, 1, 1, &ground);
    const auto batches = b.build();
    REQUIRE(batches.size() == 2);
    CHECK(batches[0].materials[0].maps.solid);
    CHECK_FALSE(batches[1].materials[0].maps.solid);
    ground.solid = false;
    render::OverlayBatcher plain;
    plain.add(faded, {}, 3, 1, 1, &ground);
    CHECK(plain.build().size() == 1);
}

TEST_CASE("painted ground covers in large pieces and blends only at its edges") {
    const auto area = [](const model::Mesh& m, bool solid) {
        double sum = 0;
        for (const auto& t : m.triangles) {
            const auto alpha = [&](int k) { return m.vertex_colors[t.vertices[k]] >> 24; };
            if ((alpha(0) == 255 && alpha(1) == 255 && alpha(2) == 255) != solid) continue;
            const Vec3 a = m.vertices[t.vertices[0]].position, b = m.vertices[t.vertices[1]].position,
                       c = m.vertices[t.vertices[2]].position;
            sum += 0.5 * ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
        }
        return sum;
    };
    model::GroundPaint paint;
    paint.layers = {{1, "a", {}}, {2, "b", {}}};
    // a in the west half, b in the east half, all of the chunk's own samples covered.
    model::PaintTile west(model::kPaintSamples), east(model::kPaintSamples);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) (x < 32 ? west : east)[static_cast<std::size_t>(y * 64 + x)] = 255;
    }
    paint.layers[0].tiles[{0, 0}] = west;
    paint.layers[1].tiles[{0, 0}] = east;
    const auto pieces = render::painted_pieces(paint, {0, 0});
    REQUIRE(pieces.size() == 2);
    CHECK(pieces[0].layer == 0);
    // Between them the lower one stays whole and the upper one fades: no floor shows through.
    constexpr double cell = 32 * 32;
    CHECK(area(pieces[0].mesh, true) == doctest::Approx(32 * 63 * cell).epsilon(0.01));
    CHECK(area(pieces[1].mesh, true) == doctest::Approx(31 * 63 * cell).epsilon(0.01));
    std::size_t faded = 0;
    for (const auto c : pieces[1].mesh.vertex_colors) faded += c >> 24 != 255;
    CHECK(faded > 0);
    CHECK(pieces[0].mesh.triangles.size() < 400); // not one square per cell
    // The samples at the low edges shape the neighbours too.
    CHECK(render::painted_chunks(paint).size() == 4);
    CHECK(render::painted_pieces(paint, {-1, 0}).size() == 1);
    CHECK(render::painted_pieces(paint, {5, 5}).empty());
}
