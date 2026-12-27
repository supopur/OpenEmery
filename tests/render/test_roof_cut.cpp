// A roof cut off (oe/render/roof_cut.hpp): the halves, what stays as it was, and the open car inside.
#include "oe/render/math.hpp"
#include "oe/render/roof_cut.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>

using namespace oe;
using namespace oe::render;

namespace {

// A closed box, 24 vertices; uv = (x + y, z).
RenderMesh box(Vec3 a, Vec3 b) {
    RenderMesh m;
    const auto quad = [&](Vec3 p, Vec3 q, Vec3 r, Vec3 s, Vec3 n) {
        const auto base = static_cast<std::uint32_t>(m.vertices.size());
        for (const Vec3 c : {p, q, r, s}) {
            Vertex v;
            v.position = c;
            v.normal = n;
            v.uv = {c.x + c.y, c.z};
            m.vertices.push_back(v);
        }
        for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) m.indices.push_back(base + i);
    };
    quad({a.x, a.y, b.z}, {b.x, a.y, b.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}, {0, 0, 1});
    quad({a.x, a.y, a.z}, {a.x, b.y, a.z}, {b.x, b.y, a.z}, {b.x, a.y, a.z}, {0, 0, -1});
    quad({b.x, a.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {b.x, a.y, b.z}, {1, 0, 0});
    quad({a.x, b.y, a.z}, {a.x, a.y, a.z}, {a.x, a.y, b.z}, {a.x, b.y, b.z}, {-1, 0, 0});
    quad({b.x, b.y, a.z}, {a.x, b.y, a.z}, {a.x, b.y, b.z}, {b.x, b.y, b.z}, {0, 1, 0});
    quad({a.x, a.y, a.z}, {b.x, a.y, a.z}, {b.x, a.y, b.z}, {a.x, a.y, b.z}, {0, -1, 0});
    m.submeshes = {{0, static_cast<std::uint32_t>(m.indices.size()), 0}};
    m.materials.resize(1);
    m.bounds = compute_bounds(m.vertices);
    return m;
}

float area(const RenderMesh& m) {
    float out = 0;
    for (std::size_t k = 0; k + 2 < m.indices.size(); k += 3) {
        const Vec3 a = m.vertices[m.indices[k]].position;
        out += 0.5f * length(cross(m.vertices[m.indices[k + 1]].position - a,
                                   m.vertices[m.indices[k + 2]].position - a));
    }
    return out;
}

const Vec3 kMin{-90, -40, 0}, kMax{90, 40, 60};

} // namespace

TEST_CASE("roof cut: a box splits in two, cut exactly") {
    const RoofCut cut = cut_roof(box(kMin, kMax), Mat4{}, 40);
    REQUIRE(cut.below);
    REQUIRE(cut.above);
    const float sides = 2 * (180 + 80);
    CHECK(area(*cut.below) == doctest::Approx(180 * 80 + sides * 40));
    CHECK(area(*cut.above) == doctest::Approx(180 * 80 + sides * 20));
    CHECK(cut.below->bounds.max.z == doctest::Approx(40));
    CHECK(cut.above->bounds.min.z == doctest::Approx(40));
    CHECK(cut.above->bounds.max.z == doctest::Approx(60));
    CHECK_FALSE(cut.above->allow_lod);
    for (const RenderMesh* half : {&*cut.below, &*cut.above}) {
        for (const Vertex& v : half->vertices) {
            CHECK(v.uv.x == doctest::Approx(v.position.x + v.position.y));
            CHECK(v.uv.y == doctest::Approx(v.position.z));
        }
    }
}

TEST_CASE("roof cut: the height is the vehicle's, triangles off the plane stay as they are") {
    const RoofCut cut = cut_roof(box(kMin, kMax), translation({0, 0, 100}), 1000);
    REQUIRE(cut.below);
    CHECK_FALSE(cut.above);
    CHECK(cut.below->vertices.size() == 24);
    CHECK(cut.below->indices == box(kMin, kMax).indices);
    const RoofCut all = cut_roof(box(kMin, kMax), translation({0, 0, 100}), 0);
    CHECK_FALSE(all.below);
    REQUIRE(all.above);
    CHECK(all.above->indices.size() == 36);
}

TEST_CASE("roof cut: the interior stays in the body and below the cut") {
    RoofCut cut = cut_roof(box(kMin, kMax), Mat4{}, 40);
    REQUIRE(cut.below);
    REQUIRE(cut.above);
    const std::size_t before = cut.below->vertices.size();
    add_car_interior(*cut.below, Mat4{}, {kMin, kMax}, cut.above->bounds, 40);
    CHECK(cut.below->vertices.size() > before);
    CHECK(cut.below->materials.size() == 4);
    for (std::size_t i = before; i < cut.below->vertices.size(); ++i) {
        const Vec3 p = cut.below->vertices[i].position;
        CHECK(p.x >= kMin.x);
        CHECK(p.x <= kMax.x);
        CHECK(p.y >= kMin.y);
        CHECK(p.y <= kMax.y);
        CHECK(p.z >= kMin.z);
        CHECK(p.z <= 46.01f); // headrests
    }
    const std::size_t roof = cut.above->vertices.size();
    add_roof_lining(*cut.above);
    CHECK(cut.above->vertices.size() > roof);
    CHECK(cut.above->bounds.max.z == doctest::Approx(60));
}

TEST_CASE("roof cut: open and degenerate meshes") {
    RenderMesh open = box(kMin, kMax);
    open.indices.resize(6); // the lid alone
    open.submeshes[0].index_count = 6;
    RoofCut cut = cut_roof(open, Mat4{}, 30);
    CHECK_FALSE(cut.below);
    REQUIRE(cut.above);
    add_car_interior(*cut.above, Mat4{}, {kMin, kMax}, {kMin, kMax}, 30);

    CHECK_FALSE(cut_roof(RenderMesh{}, Mat4{}, 0).above);
    RenderMesh bad = box(kMin, kMax);
    bad.indices[0] = 1000;
    bad.vertices[5].position.z = NAN;
    const RoofCut some = cut_roof(bad, Mat4{}, 30);
    CHECK(some.above);
    RenderMesh flat = box(kMin, {90, 40, 0});
    CHECK_FALSE(cut_roof(flat, Mat4{}, 0).above);
}
