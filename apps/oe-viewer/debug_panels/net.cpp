// Sim/Net: how smoothly the game's states reach the picture (docs/multiplayer.md "Smooth
// movement"): the server's tick loop on one side, the client's playout clock on the other.
#include "debug_hud.hpp"
#include "game_link.hpp"
#include "panels.hpp"
#include "sim_view.hpp"

#include "imgui.h"

#include <array>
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

// A row: a name, the average and the largest value of the last second; the maximum turns red
// above `limit` (0: never).
void row(const char* name, double avg, double max, double limit, const char* tip, const char* unit = "ms") {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(name);
    if (tip && *tip) {
        help_marker(tip);
    }
    ImGui::TableNextColumn();
    ImGui::Text("%.2f %s", avg, unit);
    ImGui::TableNextColumn();
    if (limit > 0 && max > limit) {
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "%.2f %s", max, unit);
    } else {
        ImGui::Text("%.2f %s", max, unit);
    }
}

void draw_net_panel(DebugContext& ctx) {
    GameLink* game = ctx.sim.game();
    if (!game) {
        ImGui::TextDisabled("Simulation not running (start with --sim).");
        return;
    }
    const server::LoopStats s = ctx.sim.server_loop_stats();
    const net::GameClient::TimelineStats& t = game->client().timeline();

    ImGui::SeparatorText("Server tick loop (last second)");
    ImGui::Text("%u ticks in %.2f s, period %.1f ms, %u over the period", s.ticks, s.window_s, s.period_ms,
                s.overruns);
    help_marker("A steady loop runs 20 ticks a second, each inside its period. 'Over the period' counts ticks "
                "whose receive, tick and send together took longer than one period: each is a pause in the "
                "game that clients see unless the playout delay hides it.");
    if (ImGui::BeginTable("loop", 3, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("");
        ImGui::TableSetupColumn("avg");
        ImGui::TableSetupColumn("max");
        ImGui::TableHeadersRow();
        row("Simulation tick", s.tick_avg_ms, s.tick_max_ms, s.period_ms,
            "Simulation::tick: movement, fire, physics, scripts, timers, callouts.");
        row("Snapshot + send", s.send_avg_ms, s.send_max_ms, s.period_ms,
            "Writing the world's state and encoding it for each client.");
        row("Receive", s.receive_avg_ms, s.receive_max_ms, s.period_ms,
            "Taking in client messages. Orders, command bars and pointer checks run command scripts here, "
            "between ticks.");
        row("Interval between ticks", s.interval_avg_ms, s.interval_max_ms, s.period_ms * 1.5,
            "From one tick's start to the next. Steady: one period each time.");
        row("Start after its time", s.late_avg_ms, s.late_max_ms, s.period_ms * 0.5,
            "How late a tick began against the schedule.");
        row("Ticks per wake-up", s.burst_avg, s.burst_max, 1.5,
            "Ticks run between two sleeps. 1 is steady; more means the loop ran behind or never sleeps.", "");
        ImGui::EndTable();
    }

    ImGui::SeparatorText("Client playout clock");
    const char* pace = game->paused() ? "paused" : "running";
    ImGui::Text("%s, %u states held, %llu taken in", pace, t.buffered, static_cast<unsigned long long>(t.states));
    if (ImGui::BeginTable("client", 3, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("");
        ImGui::TableSetupColumn("avg");
        ImGui::TableSetupColumn("max");
        ImGui::TableHeadersRow();
        row("Snapshot interval", t.interval_avg_ms, t.interval_max_ms, s.period_ms * 1.5,
            "Between the server's sends of two states, as the client saw them (per tick).");
        row("States per frame", t.per_update_avg, t.per_update_max, 2.5,
            "States the client took in at one frame. Above 1 the frame was slower than a tick; the playout "
            "clock keeps them even.",
            "");
        ImGui::EndTable();
    }
    ImGui::Text("Playout delay %.1f ticks (%.0f ms)", t.delay_ticks, t.delay_ms);
    help_marker("The picture runs this far behind the newest state. It is 2 ticks and grows up to 6 while "
                "states arrive late (jitter).");
    ImGui::Text("Behind the newest now: %.2f ticks", t.lag_ticks);
    ImGui::Text("Jitter %.2f ticks", t.jitter_ticks);
    const bool bad = t.starved_runs > 0;
    ImGui::Text("Ran out of states:");
    ImGui::SameLine();
    ImGui::TextColored(bad ? ImVec4(1.0f, 0.4f, 0.3f, 1.0f) : ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "%llu frames in %llu runs",
                       static_cast<unsigned long long>(t.starved_frames),
                       static_cast<unsigned long long>(t.starved_runs));
    help_marker("Frames where no newer state was there to show: the picture extrapolated for half a tick and "
                "then held. Each run is a visible hitch. Should stay at 0 or grow rarely.");
    ImGui::Text("Clock jumps: %llu", static_cast<unsigned long long>(t.resets));

    static std::array<float, 240> lag{};
    static int at = 0;
    lag[static_cast<std::size_t>(at)] = static_cast<float>(t.lag_ticks);
    at = (at + 1) % static_cast<int>(lag.size());
    ImGui::PlotLines("##lag", lag.data(), static_cast<int>(lag.size()), at, "ticks behind the newest", 0.0f, 8.0f,
                     ImVec2(0, 50));
}

} // namespace

void add_net_panels(DebugHud& hud) {
    hud.add_panel("Sim/Net", draw_net_panel);
}

} // namespace oe::viewer
