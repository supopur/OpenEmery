// Dents (oe/render/dents.hpp): where the metal goes, no cracks, normals and what is left alone.
#include "oe/render/dents.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <vector>

using namespace oe;
using namespace oe::render;

namespace {

// A car's side as two triangles: 180 long, 60 high, at y = -40, facing -Y.
RenderMesh panel() {
    RenderMesh m;
    for (const Vec3 p : {Vec3{-90, -40, 0}, Vec3{90, -40, 0}, Vec3{90, -40, 60}, Vec3{-90, -40, 60}}) {
        Vertex v;
        v.position = p;
        v.normal = {0, -1, 0};
        v.uv = {p.x, p.z};
        m.vertices.push_back(v);
    }
    m.indices = {0, 1, 2, 0, 2, 3};
    m.submeshes = {{0, 3, 0}, {3, 3, 0}}; // the shared edge lies between two materials
    m.materials.resize(1);
    m.bounds = compute_bounds(m.vertices);
    return m;
}

const std::vector<Dent> kSide{{{10, -40, 30}, {0, 1, 0}, 20}};

using Key = std::tuple<float, float, float>;
Key key(Vec3 p) {
    return {p.x, p.y, p.z};
}

} // namespace

TEST_CASE("dents: the struck place goes in about as deep as asked, the rest stays") {
    const auto out = dent_mesh(panel(), Mat4{}, kSide);
    REQUIRE(out);
    CHECK(out->vertices.size() > 100);
    CHECK_FALSE(out->allow_lod);
    float deepest = 0;
    for (const Vertex& v : out->vertices) {
        CHECK(std::isfinite(v.position.x + v.position.y + v.position.z));
        CHECK(length(v.normal) == doctest::Approx(1).epsilon(0.01));
        deepest = std::max(deepest, v.position.y + 40);
        if (v.uv.x < -60) {
            CHECK(v.position.y == -40);
            CHECK(v.normal == Vec3{0, -1, 0});
        }
    }
    CHECK(deepest > 14);
    CHECK(deepest < 26);
}

TEST_CASE("dents: split triangles leave no cracks and keep their materials") {
    const auto out = dent_mesh(panel(), Mat4{}, kSide);
    REQUIRE(out);
    std::map<std::pair<Key, Key>, int> edges;
    for (const Submesh& sm : out->submeshes) {
        CHECK(sm.index_count % 3 == 0);
        CHECK(sm.index_count > 3);
        for (std::uint32_t k = 0; k < sm.index_count; ++k) {
            const std::uint32_t next = k % 3 == 2 ? k - 2 : k + 1;
            Key a = key(out->vertices[out->indices[sm.first_index + k]].position);
            Key b = key(out->vertices[out->indices[sm.first_index + next]].position);
            ++edges[{std::min(a, b), std::max(a, b)}];
        }
    }
    // An edge used once must lie on the rim of the panel; a crack would show inside.
    std::size_t rim = 0;
    std::map<Key, int> ends;
    for (const auto& [edge, uses] : edges) {
        CHECK(uses <= 2);
        if (uses == 1) {
            ++rim;
            ++ends[edge.first];
            ++ends[edge.second];
        }
    }
    CHECK(rim > 4);
    CHECK(ends.size() == rim); // one closed line
    CHECK(std::ranges::all_of(ends, [](const auto& e) { return e.second == 2; }));
}

TEST_CASE("dents: a part placed in the vehicle bends like the body it belongs to") {
    // The same panel, stored turned round and moved.
    Mat4 place = translation({30, 5, 10});
    place.m[0][0] = -1;
    place.m[1][1] = -1;
    RenderMesh part = panel();
    for (Vertex& v : part.vertices) {
        v.position = {30 - v.position.x, 5 - v.position.y, v.position.z - 10};
        v.normal = v.normal * -1;
    }
    const auto body = dent_mesh(panel(), Mat4{}, kSide);
    const auto door = dent_mesh(part, place, kSide);
    REQUIRE(body);
    REQUIRE(door);
    REQUIRE(body->vertices.size() == door->vertices.size());
    for (std::size_t i = 0; i < body->vertices.size(); ++i) {
        CHECK(length(transform_point(place, door->vertices[i].position) - body->vertices[i].position) < 0.01f);
        CHECK(length(transform_direction(place, door->vertices[i].normal) - body->vertices[i].normal) < 0.05f);
    }
}

TEST_CASE("dents: metal behind the blow never passes what is in front of it") {
    float last = -1000;
    for (float y = -40; y < 60; y += 0.5f) {
        const float to = dented_point(kSide, {12, y, 28}).y;
        CHECK(to > last);
        last = to;
    }
}

TEST_CASE("dents: the crumpled metal stays smooth and never folds over") {
    // The bonnet of a car struck in the front: neighbours stay neighbours, level metal faces up.
    const std::vector<Dent> front{{{90, 5, 30}, {-1, 0, 0}, 42}};
    const float step = 1;
    for (float x = 90; x > 20; x -= step) {
        for (float y = -38; y < 38; y += step) {
            const Vec3 p = dented_point(front, {x, y, 45});
            const Vec3 back = dented_point(front, {x - step, y, 45}) - p;
            const Vec3 left = dented_point(front, {x, y + step, 45}) - p;
            CHECK(back.x < 0);
            CHECK(std::abs(back.z) < 2); // steep creases, but no tears
            CHECK(std::abs(left.z) < 2);
            CHECK(cross(left, back).z > 0);
        }
    }
}

TEST_CASE("dents: blows side by side are not deeper than the deepest") {
    const std::vector<Dent> twice{{{90, 0, 30}, {-1, 0, 0}, 40}, {{90, 25, 30}, {-1, 0, 0}, 40}};
    for (float y = -40; y <= 40; y += 2) {
        CHECK(90 - dented_point(twice, {90, y, 30}).x < 40 * 1.25f);
    }
}

TEST_CASE("dents: a wheel near the blow is knocked askew, the others stand straight") {
    const std::vector<Dent> front{{{90, 20, 30}, {-1, 0, 0}, 42}};
    const Vec3 near{55, 36, 14}, other{55, -36, 14}, rear{-55, 36, 14};
    const Mat4 bent = dented_wheel(front, near);
    const Vec3 hub = transform_point(bent, near);
    CHECK(hub.x < near.x - 10);
    const Vec3 up = transform_direction(bent, {0, 0, 1});
    CHECK(length(up) == doctest::Approx(1).epsilon(0.001));
    CHECK(up.z < 0.95f); // it leans
    CHECK(up.y < 0);     // inwards
    // Neither in the ground nor above it: the lowest point of a tyre of radius 14, 10 wide.
    float low = 1000;
    for (int i = 0; i < 64; ++i) {
        const float a = static_cast<float>(i) * 0.0981748f;
        for (const float side : {-5.0f, 5.0f}) {
            low = std::min(low, transform_point(bent, near + Vec3{14 * std::sin(a), side, 14 * std::cos(a)}).z);
        }
    }
    CHECK(std::abs(low) < 0.5f);
    // The steering turns both front wheels the same way.
    CHECK(transform_direction(bent, {1, 0, 0}).y * transform_direction(dented_wheel(front, other), {1, 0, 0}).y > 0);
    CHECK(transform_direction(dented_wheel(front, rear), {0, 0, 1}).z > 0.99f);
    CHECK(dented_wheel({}, near) == Mat4{});
    // A hard blow tears off the front wheel on its side, a soft one none.
    const std::vector<Vec3> hubs{rear, other, near};
    CHECK(broken_wheel(front, hubs) == std::size_t{2});
    CHECK_FALSE(broken_wheel(std::vector<Dent>{{{90, 20, 30}, {-1, 0, 0}, 20}}, hubs));
    CHECK_FALSE(broken_wheel(front, {}));
}

TEST_CASE("dents: a mesh out of reach or a broken dent gives nothing") {
    CHECK_FALSE(dent_mesh(panel(), Mat4{}, {}));
    CHECK_FALSE(dent_mesh(panel(), translation({1000, 0, 0}), kSide));
    CHECK_FALSE(dent_mesh(RenderMesh{}, Mat4{}, kSide));
    const std::vector<Dent> bad{{{10, -40, 30}, {0, 0, 0}, 20}, {{10, -40, 30}, {0, 1, 0}, NAN}};
    CHECK_FALSE(dent_mesh(panel(), Mat4{}, bad));
    Mat4 flat;
    flat.m[2][2] = 0;
    CHECK_FALSE(dent_mesh(panel(), flat, kSide));
}
