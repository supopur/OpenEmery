#pragma once
// Declarations for each debug panel area (apps/oe-viewer/debug_panels/<area>.cpp).

namespace oe::viewer {

class DebugHud;

void add_frame_panels(DebugHud& hud);
void add_lights_panels(DebugHud& hud);
void add_render_panels(DebugHud& hud);
void add_selection_panels(DebugHud& hud);
void add_audio_panels(DebugHud& hud);
void add_fire_panels(DebugHud& hud);

} // namespace oe::viewer
