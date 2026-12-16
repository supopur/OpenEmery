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
