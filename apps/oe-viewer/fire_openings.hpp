#pragma once
// The openings of a model (windows, glass doors) for fire: the finder moved to src/assets
// (oe/assets/openings.hpp) so that night windows, the editor and the game client share it. These
// are the viewer's names for it.

#include "oe/assets/openings.hpp"

namespace oe::viewer {

using assets::find_object_openings;
using assets::ObjectOpenings;
using assets::Opening;
using assets::OpeningFinder;
using assets::OpeningPart;
using assets::TextureWindow;

} // namespace oe::viewer
