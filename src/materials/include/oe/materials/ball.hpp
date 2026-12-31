#pragma once
// The ball that shows a material in the asset browser: drawn by the processor, so that a worker can make
// one without the renderer. Lit by a soft sky, a key and a rim light; transparent around the ball.

#include "oe/materials/convert.hpp"

namespace oe::materials {

// `set`: from convert(..., compress = false) at a small `max_side` (256 is plenty). `size`: pixels a side.
// `repeats`: how often the pictures go around the front of the ball.
model::Image draw_ball(const model::SurfaceMaterial& material, const TextureSet& set, std::uint32_t size,
                       float repeats = 1.5f);

} // namespace oe::materials
