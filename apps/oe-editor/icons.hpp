#pragma once
// The editor's pictograms: SVG files in data/engine/OpenEmery/UI/Editor (its README has the design
// rules). Each is drawn once per size, at the display's own resolution, into Dear ImGui's texture.

#include "imgui.h"

namespace oe::editor_app {

// The radius of a button's icon, as a part of the button's side.
inline constexpr float kIconShare = 0.27f;

// Draws <name>.svg in `colour`; only the coverage of the file's shapes counts, not their colours.
// `radius` reaches from the centre to the edge of the shapes, the file's margin comes on top. A file
// that is missing or broken shows as an empty box and is reported once.
void draw_svg_icon(ImDrawList& draw, const char* name, ImVec2 centre, float radius, ImU32 colour);

} // namespace oe::editor_app
