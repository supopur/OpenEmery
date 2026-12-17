#include "debug_hud.hpp"
#include "panels.hpp"
#include "sim_view.hpp"

#include "oe/drivers/renderer.hpp"
#include "game_link.hpp"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstdio>

namespace oe::viewer {
namespace {

void help_marker(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void draw_frame_panel(DebugContext& ctx) {
    static std::array<float, 240> history{};
    static int offset = 0;

    const float ms = static_cast<float>(ctx.frame_ms);
    history[static_cast<std::size_t>(offset)] = ms;
    offset = (offset + 1) % static_cast<int>(history.size());

    float peak = 16.7f;
    for (float v : history) {
        peak = std::max(peak, v);
    }
    const float fps = ctx.frame_ms > 0.001 ? static_cast<float>(1000.0 / ctx.frame_ms) : 0.0f;
    ImGui::Text("Frame: %.2f ms (%.0f fps)", ctx.frame_ms, fps);

    char overlay[64];
    std::snprintf(overlay, sizeof(overlay), "max %.1f ms", peak);
    ImGui::PlotLines("##frametime", history.data(), static_cast<int>(history.size()), offset, overlay, 0.0f,
                     peak * 1.1f, ImVec2(-1.0f, 64.0f));

    const drivers::FrameStats& s = ctx.gpu.stats();
    if (ImGui::CollapsingHeader("GPU & CPU timings", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text("Backend: %s", ctx.gpu.backend().c_str());
        ImGui::Text("Record:   %.2f ms", s.record_ms);
        help_marker("CPU time uploading per-frame data and recording GPU draw commands.");
        ImGui::Text("Acquire:  %.2f ms", s.acquire_ms);
        help_marker("CPU time waiting for a swapchain image (display vsync or GPU bound).");
        ImGui::Text("GPU wait: %.2f ms", s.gpu_wait_ms);
        help_marker("Measured only when --gpu-wait is active: time waiting for scene & shadow GPU work.");
    }

    if (ImGui::CollapsingHeader("Scene & UI stats", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text("Draws: %u (prepass %u, overlay %u, water %u, targets %u)", s.draws, s.prepass_draws,
                    s.overlay_draws, s.water_draws, s.highlight_draws);
        ImGui::Text("Instances: %u  |  Triangles: %" PRIu64, s.instances, s.triangles);
        ImGui::Text("Particles: %u slots (%u draws)", s.particles, s.particle_draws);
        ImGui::Text("Lights: %u draws  |  Coronas: %u slots", s.light_draws, s.corona_slots);
        ImGui::Text("Shadows: %u passes, %u draws, %" PRIu64 " tris", s.shadow_passes, s.shadow_draws,
                    s.shadow_triangles);
        ImGui::Text("Game UI: %u draws, %u verts", s.ui_draws, s.ui_vertices);
    }

    if (const GameLink* game = ctx.sim.game()) {
        if (ImGui::CollapsingHeader("Simulation tick", ImGuiTreeNodeFlags_DefaultOpen)) {
            const sim::TickStats st = game->last_stats();
            ImGui::Text("Total: %.2f ms (dt %.0f ms)", st.total_ms, game->dt() * 1000.0f);
            ImGui::Text("  Commands: %.2f ms  |  Movement: %.2f ms (plan %.2f ms)", st.commands_ms,
                        st.movement_ms, st.planning_ms);
            ImGui::Text("  Fire: %.2f ms  |  Physics: %.2f ms", st.fire_ms, st.physics_ms);
            ImGui::Text("Moving: %u  |  Bodies: %u  |  Routes: %u", st.moving, st.bodies,
                        st.routes_planned);
        }
    }
}

} // namespace

void add_frame_panels(DebugHud& hud) {
    hud.add_panel("View/Frame", draw_frame_panel, true);
}

} // namespace oe::viewer
