#pragma once
// Declarations for each debug panel area (apps/oe-viewer/debug_panels/<area>.cpp).

namespace oe::viewer {

class DebugHud;
struct DebugContext;

void add_frame_panels(DebugHud& hud);
void add_sim_panels(DebugHud& hud);

// Shared helper for Sim, Render, and Lights: submits cmd::SetTimeOfDay when --sim is active,
// otherwise sets Scene::day_seconds directly.
void set_time_of_day(DebugContext& ctx, double seconds);

} // namespace oe::viewer
