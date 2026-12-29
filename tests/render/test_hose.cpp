#include "oe/render/hose.hpp"

#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using namespace oe;
using namespace oe::render;

TEST_CASE("hose curve: through every point, ends kept, within the sample limit") {
    const std::vector<Vec3> control{{0, 0, 50}, {100, 0, 0}, {100, 0, 0}, {200, 150, 0}, {400, 160, 0}};
    std::vector<Vec3> samples;
    sample_hose(control, 20, 128, samples);
    REQUIRE(samples.size() > 10);
    REQUIRE(samples.size() <= 128);
    CHECK(length(samples.front() - control.front()) < 0.01f);
    CHECK(length(samples.back() - control.back()) < 0.01f);
    for (const Vec3& c : control) {
        float nearest = 1e9f;
        for (const Vec3& s : samples) nearest = std::min(nearest, length(s - c));
        CHECK(nearest < 1.0f);
    }
    for (const Vec3& s : samples) CHECK(std::isfinite(s.x + s.y + s.z));

    sample_hose(control, 1, 16, samples); // far more length than samples
    CHECK(samples.size() <= 16);
    CHECK(length(samples.back() - control.back()) < 0.01f);
}

TEST_CASE("hose mesh: fixed size, strip faces up, tube faces out") {
    const std::vector<Vec3> control{{0, 0, 0}, {300, 0, 0}, {300, 300, 0}};
    for (const std::uint32_t sides : {0u, 6u}) {
        HoseShape shape;
        shape.sides = sides;
        shape.width = 10;
        shape.samples = 64;
        std::vector<Vec3> samples;
        sample_hose(control, 30, shape.samples, samples);
        std::vector<Vertex> vertices(hose_vertex_count(shape));
        build_hose(samples, shape, vertices);
        const auto indices = hose_indices(shape);
        REQUIRE(indices.size() % 3 == 0);
        std::size_t faces = 0;
        for (std::size_t i = 0; i < indices.size(); i += 3) {
            REQUIRE(indices[i + 2] < vertices.size());
            const Vec3 a = vertices[indices[i]].position, b = vertices[indices[i + 1]].position,
                       c = vertices[indices[i + 2]].position;
            const Vec3 face = cross(b - a, c - a);
            if (length(face) < 1e-3f) continue; // the unused end
            const Vec3 normal = vertices[indices[i]].normal + vertices[indices[i + 1]].normal +
                                vertices[indices[i + 2]].normal;
            CHECK(dot(face, normal) > 0);
            ++faces;
        }
        CHECK(faces > 20);
    }
}

TEST_CASE("hose parts: two that meet share their ring, and straight stretches need no samples") {
    const std::vector<Vec3> control{{0, 0, 0}, {120, 0, 0}, {240, 40, 0}, {330, 130, 0}, {340, 260, 0}, {340, 400, 0}};
    HoseShape shape;
    shape.sides = 8;
    shape.samples = 32;
    const auto part = [&](std::size_t first, std::size_t last) {
        std::vector<HoseSample> samples;
        sample_hose_part(control, first, last, shape, false, samples);
        std::vector<Vec3> at;
        for (const auto& s : samples) at.push_back(s.at);
        std::vector<Vertex> out(hose_vertex_count(shape));
        build_hose(at, {}, {hose_way(control, first), hose_way(control, last), 0, 1}, shape, out);
        return out;
    };
    const auto a = part(0, 3), b = part(3, 5);
    for (std::size_t r = 0; r < hose_ring(shape); ++r) {
        CHECK(length(a[a.size() - hose_ring(shape) + r].position - b[r].position) < 0.01f);
    }
    std::vector<HoseSample> samples;
    const std::vector<Vec3> line{{0, 0, 0}, {500, 0, 0}, {1000, 0, 0}, {1500, 0, 0}};
    sample_hose_part(line, 0, 3, shape, false, samples);
    CHECK(samples.size() == 4);
    sample_hose_part(line, 0, 3, shape, true, samples);
    CHECK(samples.size() > 20);
}

TEST_CASE("hose cross: without pressure it is flat, wide and still on the ground") {
    HoseShape shape;
    shape.sides = 16;
    shape.samples = 2;
    shape.width = 10;
    const std::vector<Vec3> way{{0, 0, 5}, {100, 0, 5}};
    const auto extent = [&](float round) {
        const std::vector<HoseCross> cross(2, {10, round, 0xffffffff});
        std::vector<Vertex> out(hose_vertex_count(shape));
        build_hose(way, cross, {}, shape, out);
        Vec3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
        for (const Vertex& v : out) {
            low = {0, std::min(low.y, v.position.y), std::min(low.z, v.position.z)};
            high = {0, std::max(high.y, v.position.y), std::max(high.z, v.position.z)};
        }
        CHECK(low.z == doctest::Approx(0).epsilon(0.01));
        return high - low;
    };
    const Vec3 full = extent(1), empty = extent(0);
    CHECK(full.z == doctest::Approx(10).epsilon(0.01));
    CHECK(empty.z == doctest::Approx(3).epsilon(0.02));
    CHECK(empty.y > full.y * 1.3f);
}
