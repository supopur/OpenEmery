// Sim/Callouts: start one of the mod's callouts by hand, through the mod's own
// FOXCMInsertCall command (KH's call manager). The mod's scripts are not changed.
#include "debug_hud.hpp"
#include "panels.hpp"
#include "sim_view.hpp"

#include "imgui.h"

#include <cstdio>
#include <cstdlib>

namespace oe::viewer {
namespace {

void draw_callouts_panel(DebugContext& ctx) {
    const auto& calls = ctx.sim.callouts();
    if (calls.empty()) {
        ImGui::TextDisabled("No callouts: needs --sim and a freeplay map of a mod with FOXCMInsertCall or OECallout.");
        return;
    }
    static ImGuiTextFilter filter;
    static char last[160] = "";
    const auto start = [&](const SimView::Callout& call) {
        ctx.sim.start_callout(call.id);
        std::snprintf(last, sizeof last, "Asked for %d  %s", call.id, call.name.c_str());
    };
    if (ImGui::Button("Random")) {
        start(calls[static_cast<std::size_t>(std::rand()) % calls.size()]);
    }
    ImGui::SameLine();
    filter.Draw("Filter", ImGui::GetFontSize() * 12.0f);
    ImGui::TextDisabled("%s", last);
    ImGui::TextDisabled("The mod may refuse one when no place for it is free.");
    constexpr const char* kServices[] = {"Fire and technical", "Rescue", "Police"};
    for (int service = 0; service < 3; ++service) {
        if (!ImGui::CollapsingHeader(kServices[service], ImGuiTreeNodeFlags_DefaultOpen)) {
            continue;
        }
        for (const SimView::Callout& call : calls) {
            char label[200];
            std::snprintf(label, sizeof label, "%3d  %s", call.id, call.name.c_str());
            if (call.service == service && filter.PassFilter(label) && ImGui::Selectable(label)) {
                start(call);
            }
        }
    }
}

} // namespace

void add_callout_panels(DebugHud& hud) {
    hud.add_panel("Sim/Callouts", draw_callouts_panel);
}

} // namespace oe::viewer
