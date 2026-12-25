#pragma once
// Declarations for each debug panel area (apps/oe-viewer/debug_panels/<area>.cpp).

namespace oe::render {
struct GraphicsSettings;
}

namespace oe::viewer {

// Shared between the debug HUD and the front end.
void graphics_controls(render::GraphicsSettings& settings);

class DebugHud;
struct DebugContext;

void add_frame_panels(DebugHud& hud);
void add_lights_panels(DebugHud& hud);
void add_render_panels(DebugHud& hud);
void add_selection_panels(DebugHud& hud);
void add_audio_panels(DebugHud& hud);
void add_fire_panels(DebugHud& hud);
void add_sim_panels(DebugHud& hud);
void add_weather_panels(DebugHud& hud);
void add_callout_panels(DebugHud& hud);
void add_graphics_panels(DebugHud& hud);
void add_look_panels(DebugHud& hud);
void add_net_panels(DebugHud& hud);
void add_path_panels(DebugHud& hud);
void add_picking_panels(DebugHud& hud);

// Shared helper for Sim, Render, and Lights: submits cmd::SetTimeOfDay when --sim is active,
// otherwise sets Scene::day_seconds directly.
void set_time_of_day(DebugContext& ctx, double seconds);

} // namespace oe::viewer
