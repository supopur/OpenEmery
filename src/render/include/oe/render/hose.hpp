// Geometry of a fire hose lying along a smooth curve: a flat strip or a round tube.
// Every hose mesh of one shape has the same vertices and indices, so a mesh is filled again
// when its hose moves (docs/presentation.md, "Hoses").
#pragma once

#include "oe/render/mesh.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace oe::render {

struct HoseShape {
    float width = 9;            // world units (the diameter of a tube)
    std::uint32_t sides = 0;    // 0: a flat strip lying on the ground; 3 or more: a tube
    float spacing = 25;         // wanted distance between the samples along the curve
    std::uint32_t samples = 128; // at most; a longer hose gets samples farther apart
};

// Vertices across the hose at one sample.
std::uint32_t hose_ring(const HoseShape& shape);
std::size_t hose_vertex_count(const HoseShape& shape);
std::vector<std::uint32_t> hose_indices(const HoseShape& shape);

// A centripetal Catmull-Rom curve through `control`, sampled about `spacing` apart, at most
// `limit` samples; the first and last are the first and last control points. Points that
// repeat are dropped.
void sample_hose(std::span<const Vec3> control, float spacing, std::size_t limit, std::vector<Vec3>& out);

// Fills exactly hose_vertex_count(shape) vertices from at most shape.samples samples; the
// rest collapse onto the last one. u runs across the hose, v along it in widths * 4.
void build_hose(std::span<const Vec3> samples, const HoseShape& shape, std::span<Vertex> out);

} // namespace oe::render
