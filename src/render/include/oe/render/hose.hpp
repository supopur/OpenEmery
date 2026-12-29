// Geometry of a fire hose lying along a smooth curve: a flat strip or a tube, round or pressed
// flat. Every hose mesh of one shape has the same vertices and indices, so a mesh is filled
// again when its hose moves (docs/presentation.md, "Hoses").
#pragma once

#include "oe/render/mesh.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace oe::render {

struct HoseShape {
    float width = 9;            // world units (the diameter of a tube)
    std::uint32_t sides = 0;    // 0: a flat strip lying on the ground; 3 or more: a tube
    float spacing = 25;         // wanted distance between the samples along the curve
    std::uint32_t samples = 128; // at most; a longer hose gets samples farther apart
    float curve = 1;            // 0: straight from point to point, 1: a smooth curve
    float flat_height = 0.3f;   // of a tube with roundness 0, as a part of its width
};

// Vertices across the hose at one sample.
std::uint32_t hose_ring(const HoseShape& shape);
std::size_t hose_vertex_count(const HoseShape& shape);
std::vector<std::uint32_t> hose_indices(const HoseShape& shape);

struct HoseSample {
    Vec3 at;
    float along = 0; // the control point before it, and how far to the next one: 3.5 lies between 3 and 4
};

// The way of the hose at control point `i` (unit length): what two parts that meet there share.
Vec3 hose_way(std::span<const Vec3> control, std::size_t i, float curve = 1);

// A centripetal Catmull-Rom curve through `control[first..last]`, sampled about `shape.spacing`
// apart, at most `shape.samples` samples. The points around the part shape its ends, so parts
// that meet in a point make one smooth curve. A straight stretch needs no samples between its
// ends unless `dense`. No two neighbours of `control` may be closer than about a unit.
void sample_hose_part(std::span<const Vec3> control, std::size_t first, std::size_t last, const HoseShape& shape,
                      bool dense, std::vector<HoseSample>& out);

// The whole of `control`; points that repeat are dropped.
void sample_hose(std::span<const Vec3> control, float spacing, std::size_t limit, std::vector<Vec3>& out);

// What the hose is like at one sample.
struct HoseCross {
    float width = 9;
    float round = 1; // 0 empty and flat, 1 under pressure
    std::uint32_t color = 0xffffffff;
};

// How a part joins its neighbours.
struct HoseJoin {
    Vec3 first_way, last_way;      // hose_way at its ends; zero: from the samples
    float v_from = 0, v_to = 0;    // the texture along the hose; the same: by length from v_from
};

// Fills exactly hose_vertex_count(shape) vertices from at most shape.samples samples; the
// rest collapse onto the last one. u runs across the hose, v along it in widths * 4.
// `cross` is empty (all as the shape) or as long as `samples`.
void build_hose(std::span<const Vec3> samples, std::span<const HoseCross> cross, const HoseJoin& join,
                const HoseShape& shape, std::span<Vertex> out);
void build_hose(std::span<const Vec3> samples, const HoseShape& shape, std::span<Vertex> out);

} // namespace oe::render
