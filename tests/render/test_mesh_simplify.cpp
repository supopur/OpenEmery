#include "oe/render/mesh_simplify.hpp"

#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

using namespace oe;
using namespace oe::render;

namespace {

struct Soup {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;

    std::size_t triangles() const { return indices.size() / 3; }
};

SimplifyParams within(float error, float uv_error = 1.0f / 64, std::size_t target = 0) {
    SimplifyParams params;
    params.max_error = error;
    params.max_uv_error = uv_error;
    params.target_triangles = target;
    return params;
}

// A grid of `cells` by `cells` unit squares in the XY plane facing +Z, uv = position / cells.
// With `seam`, the right half has its own vertices and its uv is shifted by 0.5.
Soup grid(int cells, bool seam = false, float bump = 0) {
    Soup out;
    const auto add = [&](int x, int y, float shift) {
        Vertex v;
        const float fx = static_cast<float>(x), fy = static_cast<float>(y), size = static_cast<float>(cells);
        v.position = {fx, fy, bump * std::sin(fx * 0.7f) * std::cos(fy * 0.6f)};
        v.normal = {0, 0, 1};
        v.uv = {fx / size + shift, fy / size};
        out.vertices.push_back(v);
        return static_cast<std::uint32_t>(out.vertices.size() - 1);
    };
    for (int y = 0; y < cells; ++y) {
        for (int x = 0; x < cells; ++x) {
            const float shift = seam && x >= cells / 2 ? 0.5f : 0.0f;
            const auto a = add(x, y, shift), b = add(x + 1, y, shift), c = add(x + 1, y + 1, shift),
                       d = add(x, y + 1, shift);
            out.indices.insert(out.indices.end(), {a, b, c, a, c, d});
        }
    }
    return out;
}

Vec3 area_vector(const Soup& soup, const std::vector<std::uint32_t>& indices, std::size_t i) {
    const Vec3 a = soup.vertices[indices[i]].position;
    const Vec3 b = soup.vertices[indices[i + 1]].position, c = soup.vertices[indices[i + 2]].position;
    return cross(b - a, c - a) * 0.5f;
}

float total_area(const Soup& soup, const std::vector<std::uint32_t>& indices) {
    float sum = 0;
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        sum += length(area_vector(soup, indices, i));
    }
    return sum;
}

bool uses_position(const Soup& soup, const std::vector<std::uint32_t>& indices, float x, float y, float z) {
    return std::any_of(indices.begin(), indices.end(), [&](std::uint32_t i) {
        const Vec3 p = soup.vertices[i].position;
        return p.x == x && p.y == y && p.z == z;
    });
}

float segment_distance(Vec3 p, Vec3 a, Vec3 b) {
    const Vec3 ab = b - a;
    const float t = std::clamp(dot(p - a, ab) / dot(ab, ab), 0.0f, 1.0f);
    return length(p - (a + ab * t));
}

float surface_distance(const Soup& soup, const std::vector<std::uint32_t>& indices, Vec3 p) {
    float best = std::numeric_limits<float>::infinity();
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const Vec3 a = soup.vertices[indices[i]].position, b = soup.vertices[indices[i + 1]].position,
                   c = soup.vertices[indices[i + 2]].position;
        const Vec3 n = cross(b - a, c - a);
        const float nn = dot(n, n);
        const float v = dot(cross(p - a, c - a), n) / nn, w = dot(cross(b - a, p - a), n) / nn;
        if (v >= 0 && w >= 0 && v + w <= 1) {
            best = std::min(best, std::abs(dot(p - a, n)) / std::sqrt(nn));
        } else {
            best = std::min(
                {best, segment_distance(p, a, b), segment_distance(p, b, c), segment_distance(p, c, a)});
        }
    }
    return best;
}

// A cube of side 2 with its own vertices and normal per face, each face `cells` squares wide.
Soup cube(int cells) {
    Soup out;
    const Vec3 normals[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const Vec3 n : normals) {
        const Vec3 u{n.y, n.z, n.x};
        const Vec3 w = cross(n, u);
        const auto first = static_cast<std::uint32_t>(out.vertices.size());
        for (int y = 0; y <= cells; ++y) {
            for (int x = 0; x <= cells; ++x) {
                Vertex v;
                const float s = static_cast<float>(x) / static_cast<float>(cells);
                const float t = static_cast<float>(y) / static_cast<float>(cells);
                v.position = n + u * (2 * s - 1) + w * (2 * t - 1);
                v.normal = n;
                v.uv = {s, t};
                out.vertices.push_back(v);
            }
        }
        const auto row = static_cast<std::uint32_t>(cells + 1);
        for (std::uint32_t y = 0; y + 1 < row; ++y) {
            for (std::uint32_t x = 0; x + 1 < row; ++x) {
                const auto a = first + y * row + x;
                out.indices.insert(out.indices.end(), {a, a + 1, a + row + 1, a, a + row + 1, a + row});
            }
        }
    }
    return out;
}

} // namespace

TEST_CASE("mesh simplify: a flat grid becomes a few triangles over the same area") {
    const Soup soup = grid(32);
    const auto out = simplify(soup.vertices, soup.indices, within(0.01f));
    CHECK(out.size() % 3 == 0);
    CHECK(out.size() / 3 <= 80);
    CHECK(total_area(soup, out) == doctest::Approx(32.0 * 32.0));
    for (std::size_t i = 0; i < out.size(); i += 3) {
        CHECK(area_vector(soup, out, i).z > 0);
    }
    for (const float x : {0.0f, 32.0f}) {
        for (const float y : {0.0f, 32.0f}) {
            CHECK(uses_position(soup, out, x, y, 0));
        }
    }
}

TEST_CASE("mesh simplify: a texture seam keeps both of its sides") {
    const Soup soup = grid(32, true);
    const auto out = simplify(soup.vertices, soup.indices, within(0.01f));
    CHECK(out.size() / 3 <= 160);
    CHECK(total_area(soup, out) == doctest::Approx(32.0 * 32.0));
    for (std::size_t i = 0; i < out.size(); i += 3) {
        float middle = 0;
        for (std::size_t k = 0; k < 3; ++k) {
            middle += soup.vertices[out[i + k]].position.x / 3;
        }
        const float shift = middle > 16 ? 0.5f : 0.0f;
        for (std::size_t k = 0; k < 3; ++k) {
            const Vertex& v = soup.vertices[out[i + k]];
            CHECK(v.uv.x == doctest::Approx(v.position.x / 32 + shift));
        }
    }
}

TEST_CASE("mesh simplify: a bumpy surface stays within the error") {
    const Soup soup = grid(24, false, 0.4f);
    const float error = 0.15f;
    const auto out = simplify(soup.vertices, soup.indices, within(error, 1.0f));
    CHECK(out.size() < soup.indices.size());
    for (const Vertex& v : soup.vertices) {
        CHECK(surface_distance(soup, out, v.position) <= error * 1.05f);
    }
}

TEST_CASE("mesh simplify: a cube with hard edges stays a cube") {
    const Soup plain = cube(1);
    CHECK(simplify(plain.vertices, plain.indices, within(0.1f)) == plain.indices);

    const Soup fine = cube(8);
    const auto out = simplify(fine.vertices, fine.indices, within(0.01f));
    CHECK(out.size() < fine.indices.size() / 4);
    CHECK(total_area(fine, out) == doctest::Approx(24.0));
    for (const float x : {-1.0f, 1.0f}) {
        for (const float y : {-1.0f, 1.0f}) {
            for (const float z : {-1.0f, 1.0f}) {
                CHECK(uses_position(fine, out, x, y, z));
            }
        }
    }
    for (std::size_t i = 0; i < out.size(); i += 3) {
        const Vec3 n = normalize(area_vector(fine, out, i));
        for (std::size_t k = 0; k < 3; ++k) {
            CHECK(dot(n, fine.vertices[out[i + k]].normal) == doctest::Approx(1.0));
        }
    }
}

TEST_CASE("mesh simplify: small loose parts vanish only below the error") {
    Soup soup = grid(1);
    const auto first = static_cast<std::uint32_t>(soup.vertices.size());
    for (const Vec3 p : {Vec3{5, 5, 0}, Vec3{5.01f, 5, 0}, Vec3{5, 5.01f, 0}}) {
        Vertex v;
        v.position = p;
        v.normal = {0, 0, 1};
        soup.vertices.push_back(v);
    }
    soup.indices.insert(soup.indices.end(), {first, first + 1, first + 2});
    CHECK(simplify(soup.vertices, soup.indices, within(0.001f)).size() == 9);
    CHECK(simplify(soup.vertices, soup.indices, within(0.1f)).size() == 6);

    const std::vector<std::uint32_t> alone{first, first + 1, first + 2};
    CHECK(simplify(soup.vertices, alone, within(10.0f)) == alone);
}

TEST_CASE("mesh simplify: winding is kept") {
    Soup soup = grid(8);
    for (std::size_t i = 0; i < soup.indices.size(); i += 3) {
        std::swap(soup.indices[i + 1], soup.indices[i + 2]);
    }
    const auto out = simplify(soup.vertices, soup.indices, within(0.01f));
    CHECK(out.size() < soup.indices.size());
    for (std::size_t i = 0; i < out.size(); i += 3) {
        CHECK(area_vector(soup, out, i).z < 0);
    }
}

TEST_CASE("mesh simplify: double-sided faces keep both sides") {
    Soup soup = grid(4);
    const auto count = static_cast<std::uint32_t>(soup.vertices.size());
    for (std::uint32_t v = 0; v < count; ++v) {
        Vertex back = soup.vertices[v];
        back.normal = {0, 0, -1};
        soup.vertices.push_back(back);
    }
    const std::size_t front = soup.indices.size();
    for (std::size_t i = 0; i < front; i += 3) {
        const std::uint32_t a = soup.indices[i], b = soup.indices[i + 1], c = soup.indices[i + 2];
        soup.indices.insert(soup.indices.end(), {a + count, c + count, b + count});
    }
    const auto out = simplify(soup.vertices, soup.indices, within(0.01f));
    float up = 0, down = 0;
    for (std::size_t i = 0; i < out.size(); i += 3) {
        const float z = area_vector(soup, out, i).z;
        up += std::max(z, 0.0f);
        down += std::max(-z, 0.0f);
    }
    CHECK(up == doctest::Approx(16.0));
    CHECK(down == doctest::Approx(16.0));
}

TEST_CASE("mesh simplify: broken input is returned or cleaned") {
    Soup soup = grid(2);
    CHECK(simplify(soup.vertices, {}, within(1.0f)).empty());

    const std::vector<std::uint32_t> partial{0, 1, 2, 0};
    CHECK(simplify(soup.vertices, partial, within(1.0f)) == partial);
    const std::vector<std::uint32_t> outside{0, 1, 1000};
    CHECK(simplify(soup.vertices, outside, within(1.0f)) == outside);

    const std::vector<std::uint32_t> degenerate{0, 1, 2, 0, 0, 1};
    const std::vector<std::uint32_t> first_only{0, 1, 2};
    CHECK(simplify(soup.vertices, degenerate, within(0)) == first_only);

    // Three triangles on one edge.
    std::vector<Vertex> fan(5);
    fan[1].position = {1, 0, 0};
    fan[2].position = {0, 1, 0};
    fan[3].position = {0, -1, 0};
    fan[4].position = {0, 0, 1};
    const std::vector<std::uint32_t> shared{0, 1, 2, 0, 1, 3, 0, 1, 4};
    CHECK(simplify(fan, shared, within(0.01f)) == shared);

    soup.vertices[0].position.x = std::numeric_limits<float>::quiet_NaN();
    CHECK(simplify(soup.vertices, soup.indices, within(1.0f)) == soup.indices);
}

TEST_CASE("mesh simplify: a target stops early and results repeat") {
    const Soup soup = grid(16, false, 0.2f);
    const auto out = simplify(soup.vertices, soup.indices, within(0.3f, 1.0f, 200));
    CHECK(out.size() / 3 <= 200);
    CHECK(out.size() / 3 >= 150);
    CHECK(out == simplify(soup.vertices, soup.indices, within(0.3f, 1.0f, 200)));
}

TEST_CASE("mesh simplify: a call gives the same result whatever ran on the thread before") {
    const Soup large = grid(32, true, 0.3f), small = cube(4);
    const auto first = simplify(large.vertices, large.indices, within(0.1f, 1.0f));
    const auto boxed = simplify(small.vertices, small.indices, within(0.01f));
    CHECK(simplify(large.vertices, large.indices, within(0.1f, 1.0f)) == first);
    CHECK(simplify(small.vertices, small.indices, within(0.01f)) == boxed);
}
