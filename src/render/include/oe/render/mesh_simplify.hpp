#pragma once
// Error-bounded mesh simplification by half-edge collapses ordered by quadric error
// metrics (Garland and Heckbert 1997). No GPU and no shared state: safe on worker threads.

#include "oe/render/mesh.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace oe::render {

struct SimplifyParams {
    float max_error = 0; // world units: how far the surface may move
    // Texture coordinate drift allowed at a collapsed corner.
    float max_uv_error = 1.0f / 64;
    std::size_t target_triangles = 0; // may stop here
};

// Simplifies the triangle list `indices` over `vertices`. The result indexes the same vertices:
// a vertex only ever moves onto an existing neighbour. Vertices at a bit-equal position are one
// point; texture seams, hard edges and open borders are only shortened along themselves, and
// edges with more than two triangles keep their ends. Winding and triangle order are kept.
//
// Degenerate triangles are dropped. Loose parts whose bounding-box diagonal is below max_error
// are removed, smallest first, but never the last triangle. Returns the input unchanged if its
// size is not a multiple of 3, an index is out of range or a used position is not finite.
// Deterministic.
std::vector<std::uint32_t> simplify(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices,
                                    const SimplifyParams& params);

} // namespace oe::render
