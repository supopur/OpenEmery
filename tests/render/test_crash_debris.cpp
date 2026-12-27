// Debris of a crash (oe/render/crash_debris.hpp): it lands, lies flat and still, and stays drawable.
#include "oe/render/crash_debris.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace oe;
using namespace oe::render;

namespace {

RenderMesh side_panel() {
    RenderMesh m;
    for (const Vec3 p : {Vec3{-90, -40, 0}, Vec3{90, -40, 0}, Vec3{90, -40, 60}, Vec3{-90, -40, 60}}) {
        Vertex v;
        v.position = p;
        v.normal = {0, -1, 0};
        v.uv = {p.x / 180 + 0.5f, p.z / 60};
        m.vertices.push_back(v);
    }
    m.indices = {0, 1, 2, 0, 2, 3};
    m.submeshes = {{0, 6, 0}};
    m.materials.resize(1);
    return m;
}

CrashHit side_hit() {
    CrashHit hit;
    hit.point = {1010, 460, 130}; // 30 above ground at 100
    hit.out = {0, -1, 0};
    hit.velocity = {400, 300, 0};
    hit.strength = 500;
    hit.seed = 7;
    return hit;
}

} // namespace

TEST_CASE("crash debris: every piece lands on the ground and comes to rest") {
    CrashDebris debris(side_hit(), side_panel(), translation({1000, 500, 100}), [](float, float) { return 100.0f; });
    CHECK(debris.pieces() > 60);
    CHECK(debris.pieces() < 300);
    CHECK_FALSE(debris.resting());
    float highest = 0, seconds = 0;
    while (!debris.resting() && seconds < 10) {
        CHECK(debris.advance(0.016f));
        seconds += 0.016f;
        for (const Vec3 p : debris.positions()) {
            highest = std::max(highest, p.z);
        }
    }
    CHECK(debris.resting());
    CHECK(seconds < 4);
    CHECK(highest > 135);
    for (const Vec3 p : debris.positions()) {
        CHECK(p.z >= 100);
        CHECK(p.z < 103);
        CHECK(std::hypot(p.x - 1010, p.y - 460) < 900);
    }
    CHECK_FALSE(debris.advance(0.016f));
    for (const Vertex& v : debris.mesh().vertices) { // flat on the road, nothing on edge or under it
        const float z = v.position.z + debris.origin().z;
        CHECK(z > 99);
        CHECK(z < 105);
        CHECK(length(v.normal) == doctest::Approx(1).epsilon(0.02));
    }
}

TEST_CASE("crash debris: a valid mesh with chips of the car's own paint") {
    const CrashDebris debris(side_hit(), side_panel(), translation({1000, 500, 100}), [](float, float) { return 100.0f; });
    const RenderMesh& m = debris.mesh();
    REQUIRE(m.materials.size() == 2);
    REQUIRE(m.submeshes.size() == 2);
    CHECK(m.submeshes[0].material == 0);
    CHECK(m.submeshes[0].index_count + m.submeshes[1].index_count == m.indices.size());
    CHECK(std::ranges::all_of(m.indices, [&](std::uint32_t i) { return i < m.vertices.size(); }));
    // The hit is in the middle of the panel's length: so is the picture on the chips.
    for (std::uint32_t k = 0; k < m.submeshes[0].index_count; ++k) {
        const Vec2 uv = m.vertices[m.indices[k]].uv;
        CHECK(uv.x > -0.1f);
        CHECK(uv.x < 1.1f);
        CHECK(std::isfinite(uv.y));
    }
}

TEST_CASE("crash debris: the same hit breaks the same way, a harder one breaks more") {
    const auto ground = [](float, float) { return 100.0f; };
    CrashDebris a(side_hit(), side_panel(), Mat4{}, ground), b(side_hit(), side_panel(), Mat4{}, ground);
    a.advance(0.5f);
    b.advance(0.5f);
    CHECK(a.positions() == b.positions());
    CrashHit soft = side_hit();
    soft.strength = 150;
    CHECK(CrashDebris(soft, side_panel(), Mat4{}, ground).pieces() < a.pieces());
    // A vehicle without geometry still loses glass and plastic.
    CHECK(CrashDebris(side_hit(), RenderMesh{}, Mat4{}, ground).pieces() > 40);
}
