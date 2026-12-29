#pragma once
// Draws an interface into a picture without a GPU, for oe-bugsquasher: the graphics driver may be what
// crashed. Upright rectangles only, which is all a UiDrawList has except its lines.

#include "oe/model/image.hpp"
#include "oe/render/ui.hpp"

#include <span>

namespace oe::render {

// Over what `target` holds. `textures[id]` is the picture of texture `id`; 0 or a missing one is white.
void draw_ui(const UiDrawList& list, std::span<const model::Image> textures, model::Image& target);

} // namespace oe::render
