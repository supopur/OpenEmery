#include "oe/render/mesh_order.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <random>
#include <span>
#include <utility>
#include <vector>

using namespace oe;
using render::RenderMesh;
using render::Vertex;

namespace {

using Corner = std::array<std::uint32_t, 9>; // every bit of a vertex
using Triangle = std::array<Corner, 3>;

// The triangles of a range by their corners' attributes, each rotated to a fixed start (which
// keeps the winding), sorted.
std::vector<Triangle> triangles(const RenderMesh& mesh, const std::vector<std::uint32_t>& indices,
                                const render::Submesh& sm) {
    std::vector<Triangle> out;
    for (std::size_t i = sm.first_index; i < std::size_t{sm.first_index} + sm.index_count; i += 3) {
        Triangle t;
        for (std::size_t c = 0; c < 3; ++c) {
            t[c] = std::bit_cast<Corner>(mesh.vertices[indices[i + c]]);
        }
        const Triangle u{t[1], t[2], t[0]}, v{t[2], t[0], t[1]};
        out.push_back(std::min({t, u, v}));
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::vector<Triangle>> by_submesh(const RenderMesh& mesh) {
    std::vector<std::vector<Triangle>> out;
    for (const auto& sm : mesh.submeshes) {
        out.push_back(triangles(mesh, mesh.indices, sm));
    }
    return out;
}

Vertex vertex(float x, float y) {
    Vertex v;
    v.position = {x, y, 0};
    v.normal = {0, 0, 1};
    v.uv = {x, y};
    return v;
}

// A grid of side x side quads in two submeshes, every triangle with three vertices of its own,
// the triangles of each submesh shuffled.
RenderMesh loose_grid(unsigned side) {
    RenderMesh mesh;
    std::mt19937 random(7);
    for (unsigned half = 0; half < 2; ++half) {
        std::vector<std::array<Vertex, 3>> list;
        for (unsigned y = half * side / 2; y < (half + 1) * side / 2; ++y) {
            for (unsigned x = 0; x < side; ++x) {
                const auto fx = static_cast<float>(x), fy = static_cast<float>(y);
                list.push_back({vertex(fx, fy), vertex(fx + 1, fy), vertex(fx + 1, fy + 1)});
                list.push_back({vertex(fx, fy), vertex(fx + 1, fy + 1), vertex(fx, fy + 1)});
            }
        }
        for (std::size_t i = list.size(); i > 1; --i) {
            std::swap(list[i - 1], list[random() % i]);
        }
        const auto first = static_cast<std::uint32_t>(mesh.indices.size());
        for (const auto& t : list) {
            for (const Vertex& v : t) {
                mesh.indices.push_back(static_cast<std::uint32_t>(mesh.vertices.size()));
                mesh.vertices.push_back(v);
            }
        }
        mesh.submeshes.push_back({first, static_cast<std::uint32_t>(mesh.indices.size()) - first, half});
    }
    return mesh;
}

void optimize(RenderMesh& mesh) {
    render::weld_vertices(mesh);
    for (const auto& sm : mesh.submeshes) {
        render::order_for_cache(std::span(mesh.indices).subspan(sm.first_index, sm.index_count),
                                static_cast<std::uint32_t>(mesh.vertices.size()));
    }
    render::order_vertices(mesh);
}

} // namespace

TEST_CASE("mesh order: welding merges equal vertices and keeps every triangle") {
    RenderMesh mesh = loose_grid(8);
    const auto before = by_submesh(mesh);
    render::weld_vertices(mesh);
    CHECK(mesh.vertices.size() == 81);
    CHECK(mesh.indices.size() == 8 * 8 * 6);
    CHECK(by_submesh(mesh) == before);
}

TEST_CASE("mesh order: welding keeps vertices that differ in any attribute") {
    RenderMesh mesh;
    mesh.vertices = {vertex(0, 0), vertex(1, 0), vertex(0, 1), vertex(0, 0), vertex(0, 0)};
    mesh.vertices[3].color = 0xff000000;
    mesh.vertices[4].position.z = -0.0f;
    mesh.indices = {0, 1, 2, 3, 1, 2, 4, 1, 2};
    mesh.submeshes = {{0, 9, 0}};
    render::weld_vertices(mesh);
    CHECK(mesh.vertices.size() == 5);
    CHECK(mesh.indices.size() == 9);
}

TEST_CASE("mesh order: welding drops degenerate triangles and moves the ranges") {
    RenderMesh mesh;
    mesh.vertices = {vertex(0, 0), vertex(1, 0), vertex(0, 1), vertex(0, 0)};
    mesh.vertices[3].color = 0xff000000; // another vertex at the position of the first
    mesh.indices = {0, 1, 1, 0, 1, 2, 0, 3, 2, 2, 1, 0};
    mesh.submeshes = {{0, 6, 0}, {6, 3, 1}, {9, 3, 2}};
    render::weld_vertices(mesh);
    CHECK(mesh.indices == std::vector<std::uint32_t>{0, 1, 2, 2, 1, 0});
    REQUIRE(mesh.submeshes.size() == 3);
    CHECK(mesh.submeshes[0].first_index == 0);
    CHECK(mesh.submeshes[0].index_count == 3);
    CHECK(mesh.submeshes[1].first_index == 3);
    CHECK(mesh.submeshes[1].index_count == 0);
    CHECK(mesh.submeshes[2].first_index == 3);
    CHECK(mesh.submeshes[2].index_count == 3);
}

TEST_CASE("mesh order: the whole optimisation keeps each submesh's triangles") {
    RenderMesh mesh = loose_grid(16);
    const auto before = by_submesh(mesh);
    optimize(mesh);
    CHECK(mesh.vertices.size() == 17 * 17);
    CHECK(by_submesh(mesh) == before);
    std::uint32_t next = 0; // vertices are numbered in order of first use
    for (const std::uint32_t i : mesh.indices) {
        REQUIRE(i <= next);
        if (i == next) {
            ++next;
        }
    }
    CHECK(next == mesh.vertices.size());
}

TEST_CASE("mesh order: a shuffled grid gets cache friendly") {
    RenderMesh mesh = loose_grid(64);
    render::weld_vertices(mesh);
    CHECK(render::cache_misses(mesh.indices) > 1.5f);
    optimize(mesh);
    CHECK(render::cache_misses(mesh.indices) < 0.8f);
}

TEST_CASE("mesh order: the same input gives the same output") {
    RenderMesh a = loose_grid(16), b = loose_grid(16);
    optimize(a);
    optimize(b);
    CHECK(a.indices == b.indices);
    REQUIRE(a.vertices.size() == b.vertices.size());
    for (std::size_t i = 0; i < a.vertices.size(); ++i) {
        CHECK(std::bit_cast<Corner>(a.vertices[i]) == std::bit_cast<Corner>(b.vertices[i]));
    }
}

TEST_CASE("mesh order: position indices share vertices across seams") {
    RenderMesh mesh = loose_grid(4);
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        mesh.vertices[i].color = static_cast<std::uint32_t>(i); // nothing welds
    }
    const auto positions = render::position_indices(mesh);
    REQUIRE(positions.size() == mesh.indices.size());
    for (std::size_t i = 0; i < positions.size(); ++i) {
        CHECK(mesh.vertices[positions[i]].position == mesh.vertices[mesh.indices[i]].position);
    }
    auto used = positions;
    std::sort(used.begin(), used.end());
    used.erase(std::unique(used.begin(), used.end()), used.end());
    CHECK(used.size() == 25);
}

TEST_CASE("mesh order: unused vertices go and skinned data follows its vertex") {
    RenderMesh mesh;
    mesh.vertices = {vertex(9, 9), vertex(0, 0), vertex(1, 0), vertex(0, 1)};
    mesh.skinned_vertices.resize(4);
    for (std::size_t i = 0; i < 4; ++i) {
        mesh.skinned_vertices[i].color = static_cast<std::uint32_t>(i);
    }
    mesh.indices = {3, 1, 2};
    render::order_vertices(mesh);
    CHECK(mesh.indices == std::vector<std::uint32_t>{0, 1, 2});
    REQUIRE(mesh.vertices.size() == 3);
    REQUIRE(mesh.skinned_vertices.size() == 3);
    CHECK(mesh.vertices[0].position == Vec3{0, 1, 0});
    CHECK(mesh.skinned_vertices[0].color == 3);
    CHECK(mesh.skinned_vertices[1].color == 1);
}

TEST_CASE("mesh order: empty meshes and one triangle") {
    RenderMesh empty;
    optimize(empty);
    CHECK(empty.vertices.empty());
    CHECK(render::position_indices(empty).empty());
    CHECK(render::cache_misses(empty.indices) == 0.0f);

    RenderMesh one;
    one.vertices = {vertex(0, 0), vertex(1, 0), vertex(0, 1)};
    one.indices = {0, 1, 2};
    one.submeshes = {{0, 3, 0}};
    const auto before = by_submesh(one);
    optimize(one);
    CHECK(by_submesh(one) == before);
    CHECK(render::cache_misses(one.indices) == 3.0f);
    CHECK(render::cache_misses(one.indices, 0) == 3.0f);
}

TEST_CASE("mesh order: indices out of range leave the mesh alone") {
    RenderMesh mesh;
    mesh.vertices = {vertex(0, 0), vertex(1, 0), vertex(0, 1), vertex(0, 0)};
    mesh.indices = {0, 1, 2, 2, 1, std::numeric_limits<std::uint32_t>::max()};
    mesh.submeshes = {{0, 6, 0}};
    const auto indices = mesh.indices;
    optimize(mesh);
    CHECK(mesh.indices == indices);
    CHECK(mesh.vertices.size() == 4);
    CHECK(render::position_indices(mesh) == indices);
}
