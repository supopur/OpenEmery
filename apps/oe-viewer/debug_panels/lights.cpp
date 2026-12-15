#include "debug_hud.hpp"
#include "panels.hpp"
#include "scene.hpp"
#include "sim_view.hpp"
#include "view_lights.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/model/light.hpp"
#include "oe/render/lights.hpp"
#include "oe/sim/commands.hpp"
#include "oe/sim/lights.hpp"
#include "oe/sim/runner.hpp"

#include "imgui.h"

#include <algorithm>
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

void format_hhmm(double seconds, char* buf, std::size_t size) {
    int total_min = static_cast<int>(seconds / 60.0) % (24 * 60);
    if (total_min < 0) {
        total_min += 24 * 60;
    }
    std::snprintf(buf, size, "%02d:%02d", total_min / 60, total_min % 60);
}

std::uint16_t snapshot_groups(const sim::Snapshot& snap, sim::ObjectId id) {
    const auto it = std::lower_bound(snap.lights.begin(), snap.lights.end(), id,
                                     [](const sim::ObjectLights& l, sim::ObjectId v) {
                                         return l.id.value < v.value;
                                     });
    return (it != snap.lights.end() && it->id == id) ? it->groups : 0;
}

void draw_selection_section(DebugContext& ctx) {
    if (!ImGui::CollapsingHeader("Selection (--sim)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    sim::SimRunner* runner = ctx.sim.runner();
    if (!runner) {
        ImGui::TextDisabled("Requires --sim");
        return;
    }
    const auto& sel = ctx.sim.selection();
    if (sel.empty()) {
        ImGui::TextDisabled("No selection");
        return;
    }
    const sim::SimRunner::View view = runner->view();
    if (!view.latest) {
        ImGui::TextDisabled("Waiting for snapshot...");
        return;
    }
    const sim::Snapshot& snap = *view.latest;
    std::uint16_t any_groups = 0;
    for (sim::ObjectId id : sel) {
        any_groups |= snapshot_groups(snap, id);
    }

    ImGui::Text("Selected: %zu object(s)", sel.size());

    auto toggle_group = [&](const char* label, model::LightGroup group, sim::LightKind kind) {
        bool on = (any_groups & sim::light_bit(group)) != 0;
        if (ImGui::Checkbox(label, &on)) {
            const std::uint32_t val = on ? 1u : 0u;
            for (sim::ObjectId id : sel) {
                runner->submit(sim::cmd::SetLight{id, kind, val});
            }
        }
    };

    toggle_group("Blue (F1)", model::LightGroup::Blue, sim::LightKind::Blue);
    ImGui::SameLine();
    toggle_group("Head (F2)", model::LightGroup::Head, sim::LightKind::Head);
    toggle_group("Brake", model::LightGroup::Brake, sim::LightKind::Brake);
    ImGui::SameLine();
    toggle_group("Special", model::LightGroup::Special, sim::LightKind::Special);

    const std::uint32_t blinker =
        ((any_groups & sim::light_bit(model::LightGroup::BlinkerLeft)) ? 1u : 0u) |
        ((any_groups & sim::light_bit(model::LightGroup::BlinkerRight)) ? 2u : 0u);
    ImGui::Text("Blinkers (F3):");
    auto blinker_btn = [&](const char* label, std::uint32_t mode) {
        ImGui::SameLine();
        const bool active = blinker == mode;
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::SmallButton(label)) {
            for (sim::ObjectId id : sel) {
                runner->submit(sim::cmd::SetLight{id, sim::LightKind::Blinker, mode});
            }
        }
        if (active) {
            ImGui::PopStyleColor();
        }
    };
    blinker_btn("Off", 0);
    blinker_btn("Left", 1);
    blinker_btn("Right", 2);
    blinker_btn("Hazard", 3);
}

void draw_forced_section(ViewLights& vl) {
    if (!ImGui::CollapsingHeader("Forced groups (all objects)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    auto bit_box = [&](const char* label, model::LightGroup g) {
        const std::uint16_t mask = sim::light_bit(g);
        bool on = (vl.forced_groups & mask) != 0;
        if (ImGui::Checkbox(label, &on)) {
            if (on) {
                vl.forced_groups |= mask;
            } else {
                vl.forced_groups &= static_cast<std::uint16_t>(~mask);
            }
        }
    };

    bit_box("Blue##force", model::LightGroup::Blue);
    ImGui::SameLine();
    bit_box("Head##force", model::LightGroup::Head);
    ImGui::SameLine();
    bit_box("Brake##force", model::LightGroup::Brake);
    ImGui::SameLine();
    bit_box("Special##force", model::LightGroup::Special);

    bit_box("Left##force", model::LightGroup::BlinkerLeft);
    ImGui::SameLine();
    bit_box("Right##force", model::LightGroup::BlinkerRight);
    ImGui::SameLine();
    const std::uint16_t hazard_mask =
        sim::light_bit(model::LightGroup::BlinkerLeft) | sim::light_bit(model::LightGroup::BlinkerRight);
    bool hazard = (vl.forced_groups & hazard_mask) == hazard_mask;
    if (ImGui::Checkbox("Hazard##force", &hazard)) {
        if (hazard) {
            vl.forced_groups |= hazard_mask;
        } else {
            vl.forced_groups &= static_cast<std::uint16_t>(~hazard_mask);
        }
    }

    bit_box("Green##force", model::LightGroup::TrafficGreen);
    ImGui::SameLine();
    bit_box("Yellow##force", model::LightGroup::TrafficYellow);
    ImGui::SameLine();
    bit_box("Red##force", model::LightGroup::TrafficRed);
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear")) {
        vl.forced_groups = 0;
    }
}

void draw_night_section(DebugContext& ctx) {
    if (!ImGui::CollapsingHeader("Time of day & night", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    double day_seconds = ctx.scene.day_seconds;
    bool night = ctx.scene.night();
    if (const sim::SimRunner* runner = ctx.sim.runner()) {
        if (const auto latest = runner->view().latest) {
            day_seconds = latest->time_of_day;
            night = latest->night;
        }
    }
    char now_buf[16];
    format_hhmm(day_seconds, now_buf, sizeof(now_buf));
    ImGui::Text("Clock: %s  |  Night: %s", now_buf, night ? "Yes" : "No");
    if (ctx.scene.time_gradient) {
        char from_buf[16];
        char to_buf[16];
        format_hhmm(ctx.scene.day_cycle.night_from, from_buf, sizeof(from_buf));
        format_hhmm(ctx.scene.day_cycle.night_to, to_buf, sizeof(to_buf));
        ImGui::SameLine();
        ImGui::TextDisabled("(%s-%s)", from_buf, to_buf);
    } else {
        ImGui::TextDisabled("No time gradient (--time-of-day off or model view)");
    }
    if (ImGui::SmallButton("Day (12:00)")) {
        set_time_of_day(ctx, 12.0 * 3600.0);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Night (23:00)")) {
        set_time_of_day(ctx, 23.0 * 3600.0);
    }
    help_marker("Quick jump; full time-of-day slider lives in Sim/Sim.");
}

void draw_render_section(DebugContext& ctx, ViewLights& vl) {
    if (!ImGui::CollapsingHeader("Passes & flash", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    // The same parts --light-parts chooses.
    unsigned parts = vl.parts;
    ImGui::CheckboxFlags("Coronas", &parts, render::kLightCoronas);
    ImGui::SameLine();
    ImGui::CheckboxFlags("Lit polygons", &parts, render::kLightPolygons);
    ImGui::SameLine();
    ImGui::CheckboxFlags("Radiation", &parts, render::kLightRadiation);
    vl.parts = static_cast<std::uint8_t>(parts);
    if (bool enhanced = vl.enhanced; ImGui::Checkbox("Better look (F4)", &enhanced)) {
        // As F4: the viewer's lights and the simulation's switch together.
        vl.enhanced = enhanced;
        if (ctx.model_lights) {
            ctx.model_lights->enhanced = enhanced;
        }
        ctx.sim.enhance_lights(enhanced);
    }
    help_marker("Lamps light their surroundings; off: the original's look (--lights legacy).");

    ImGui::SliderFloat("Flash speed", &vl.flash_speed, 0.0f, 4.0f, "%.2fx");
    help_marker("Multiplier on flash curve time (0 freezes flashing).");
    ImGui::SameLine();
    if (ImGui::SmallButton("1x")) {
        vl.flash_speed = 1.0f;
    }
}

void draw_stats_section(DebugContext& ctx, const ViewLights& vl) {
    if (!ImGui::CollapsingHeader("Counts drawn", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    const drivers::FrameStats& gs = ctx.gpu.stats();
    ImGui::Text("GPU: %u light draws  |  %u corona slots", gs.light_draws, gs.corona_slots);

    const render::LightFrame* lf = vl.frame();
    if (!lf || lf->empty()) {
        ImGui::TextDisabled("No lit objects in view");
        return;
    }
    std::uint32_t coronas = 0;
    std::uint32_t poly_tris = 0;
    std::uint32_t rad_quads = 0;
    for (const render::LightDraw& d : lf->draws) {
        const render::LightSetRange& s = lf->library->set(d.set);
        coronas += d.count * s.corona_count;
        poly_tris += d.count * (s.brighten_count + s.darken_count) / 3;
        rad_quads += d.count * s.glow_count / 6;
    }
    ImGui::Text("Frame: %zu objects, %zu batches", lf->objects.size(), lf->draws.size());
    ImGui::Text("Emitters: %u coronas, %u poly tris, %u rad quads", coronas, poly_tris, rad_quads);
    if (lf->library) {
        ImGui::Text("Library: %zu sets, %zu records (%zu/%u corona, %zu/%u lightmap tex)",
                    lf->library->set_count(), lf->library->records().size(),
                    lf->library->corona_images().size(), render::kCoronaTextureLayers,
                    lf->library->lightmap_images().size(), render::kLightmapTextureLayers);
    }
}

void draw_lights_panel(DebugContext& ctx) {
    ViewLights* vl = ctx.sim.running() ? &ctx.sim.view_lights() : ctx.model_lights;
    draw_selection_section(ctx);
    if (vl) {
        draw_forced_section(*vl);
    }
    draw_night_section(ctx);
    if (vl) {
        draw_render_section(ctx, *vl);
        draw_stats_section(ctx, *vl);
    }
}

} // namespace

void add_lights_panels(DebugHud& hud) {
    hud.add_panel("Lights/Lights", draw_lights_panel);
}

} // namespace oe::viewer
