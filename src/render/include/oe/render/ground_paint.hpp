#pragma once
// Painted ground as triangles: for every material the area it covers alone, in large pieces, and its soft
// edge, which is blended. Only the edges are drawn more than once.

#include "oe/model/ground_paint.hpp"
#include "oe/model/mesh.hpp"

#include <cstddef>
#include <vector>

namespace oe::render {

struct PaintedPiece {
    std::size_t layer = 0; // of GroundPaint::layers
    model::Mesh mesh;      // flat, below any ground: OverlayBatcher drapes it; the colours' alpha is its cover
};

// The pieces of one chunk, the lowest layer first.
std::vector<PaintedPiece> painted_pieces(const model::GroundPaint& paint, model::PaintChunk chunk);
// Every chunk that has something to draw. A sample at a chunk's low edge also shapes the chunk before it.
std::vector<model::PaintChunk> painted_chunks(const model::GroundPaint& paint);

} // namespace oe::render
