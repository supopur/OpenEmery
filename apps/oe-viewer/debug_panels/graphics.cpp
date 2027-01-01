// View/Graphics: the tier and every field of render::GraphicsSettings (docs/graphics-plan.md
// section 2). The fields are drawn from visit_graphics_fields, so a stage that adds one to the
// settings gets its control here without touching this file. The panel only changes the settings;
// main.cpp applies them to the scene every frame, the same way the command line flags do.

#include "debug_hud.hpp"
#include "panels.hpp"
#include "ray_view.hpp"
#include "sim_view.hpp"
#include "view_lights.hpp"

#include "oe/drivers/mod_session.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/render/graphics_settings.hpp"

#include "imgui.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

namespace oe::viewer {
namespace {

void help_marker(const char* text) {
    if (!text || !*text) {
        return;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

// Draws a control for each field; `changed` says whether any was edited.
struct PanelVisitor {
    bool changed = false;
    const char* last_group = nullptr;

    void head(const render::GraphicsField& f) {
        if (!last_group || std::strcmp(last_group, f.group) != 0) {
            last_group = f.group;
            ImGui::SeparatorText(render::graphics_group_title(f.group));
        }
        ImGui::PushID(f.group);
        ImGui::PushID(f.key);
    }
    void tail(const render::GraphicsField& f) {
        help_marker(f.help);
        ImGui::PopID();
        ImGui::PopID();
    }

    template <class T> void flag(const render::GraphicsField& f, T& value) {
        head(f);
        bool on = value;
        if (ImGui::Checkbox(f.label, &on)) {
            value = on;
            changed = true;
        }
        tail(f);
    }
    template <class T> void real(const render::GraphicsField& f, T& value, float lo, float hi) {
        head(f);
        float x = value;
        if (ImGui::SliderFloat(f.label, &x, lo, hi, "%.2f")) {
            value = x;
            changed = true;
        }
        tail(f);
    }
    template <class T> void whole(const render::GraphicsField& f, T& value, unsigned lo, unsigned hi) {
        head(f);
        int x = static_cast<int>(value);
        const bool edited =
            hi - lo <= 64
                ? ImGui::SliderInt(f.label, &x, static_cast<int>(lo), static_cast<int>(hi))
                : ImGui::DragInt(f.label, &x, static_cast<float>(hi - lo) / 200.0f, static_cast<int>(lo),
                                 static_cast<int>(hi), "%d", ImGuiSliderFlags_AlwaysClamp);
        if (edited) {
            value = static_cast<T>(x);
            changed = true;
        }
        tail(f);
    }
    template <class T> void one_of(const render::GraphicsField& f, T& value, std::span<const std::uint32_t> allowed) {
        head(f);
        if (ImGui::BeginCombo(f.label, std::to_string(value).c_str())) {
            for (const std::uint32_t a : allowed) {
                if (ImGui::Selectable(std::to_string(a).c_str(), a == value)) {
                    value = static_cast<T>(a);
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        tail(f);
    }
    template <class E> void choice(const render::GraphicsField& f, E& value, std::span<const char* const> names) {
        head(f);
        int i = static_cast<int>(value);
        const bool known = i >= 0 && static_cast<std::size_t>(i) < names.size();
        if (ImGui::BeginCombo(
                f.label, known ? render::graphics_choice_title(names[static_cast<std::size_t>(i)]) : "")) {
            for (std::size_t k = 0; k < names.size(); ++k) {
                if (ImGui::Selectable(render::graphics_choice_title(names[k]),
                                      k == static_cast<std::size_t>(i))) {
                    value = static_cast<E>(k);
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        tail(f);
    }
};

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

} // namespace

void graphics_controls(render::GraphicsSettings& g) {
    // The tier sets every field; any single field can be changed after it ("Custom").
    ImGui::TextUnformatted("Tier");
    for (const render::GraphicsTier tier : render::kGraphicsTiers) {
        ImGui::SameLine();
        const bool current = g.tier == tier;
        if (current) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        static constexpr const char* kNames[] = {"Low", "Medium", "High", "Ultra"};
        if (ImGui::Button(kNames[static_cast<std::size_t>(tier)])) {
            g = g.with_tier(tier);
        }
        if (current) {
            ImGui::PopStyleColor();
        }
    }
    help_marker("Sets mesh detail, anti-aliasing, shadows and effects. MSAA changes can briefly pause rendering.");
    if (g.is_custom()) {
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.4f, 1), "Custom: differs from %s", render::to_string(g.tier));
        ImGui::SameLine();
        if (ImGui::SmallButton("Reset to tier")) {
            g = g.with_tier(g.tier);
        }
    }
    PanelVisitor visitor;
    render::visit_graphics_fields(g, visitor);
    if (visitor.changed) {
        g.sanitize();
    }
}

namespace {

void draw_graphics_panel(DebugContext& ctx) {
    if (!ctx.graphics) {
        ImGui::TextDisabled("No graphics settings in this program");
        return;
    }
    render::GraphicsSettings& g = *ctx.graphics;

    const auto active = ctx.gpu.msaa_samples();
    ImGui::Text("Active MSAA: %ux", active);
    if (active != g.anti_aliasing.msaa_samples) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.f, .8f, .4f, 1.f), "Requested %ux is inactive",
                           g.anti_aliasing.msaa_samples);
    }
    graphics_controls(g);
    if (ctx.mod_shaders && ctx.reload_mod_shaders && !ctx.mod_shaders->mods().empty()) {
        ImGui::SeparatorText("Mod shaders");
        for (const std::string& mod : ctx.mod_shaders->mods()) {
            bool trusted = ctx.mod_shaders->trusted(mod);
            if (ImGui::Checkbox(("Trust " + mod).c_str(), &trusted)) {
                ctx.mod_shaders->set_trusted(mod, trusted);
                *ctx.reload_mod_shaders = true;
            }
        }
        if (ImGui::Button("Reload")) {
            ctx.mod_shaders->retry();
            *ctx.reload_mod_shaders = true;
        }
        help_marker("Reads the .oes files again. Particle, fog, bloom and similar stages change with the "
                    "next scene.");
        for (const auto& m : ctx.gpu.mod_shader_messages()) {
            const std::string text = drivers::describe(m);
            if (m.problem) {
                ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1), "%s", text.c_str());
            } else {
                ImGui::TextUnformatted(text.c_str());
            }
        }
    }
    ImGui::Separator();
    if (!ctx.graphics_file || ctx.graphics_file->empty()) {
        ImGui::TextDisabled("No preferences folder: nothing can be saved");
        return;
    }
    static std::string status;
    if (ImGui::Button("Save")) {
        const auto saved = render::save_graphics_settings(*ctx.graphics_file, g);
        status = saved ? "Saved" : saved.error().message;
    }
    help_marker("Writes graphics.toml in your preferences folder; oe-viewer and oe-editor read it at start.");
    ImGui::SameLine();
    if (ImGui::Button("Load saved")) {
        const render::GraphicsSettingsLoad loaded = render::load_graphics_settings(*ctx.graphics_file);
        if (loaded.found) {
            g = loaded.settings;
            status = loaded.warnings.empty() ? "Loaded" : "Loaded, with warnings (see the console)";
        } else {
            status = "No saved file";
        }
        for (const std::string& warning : loaded.warnings) {
            std::fprintf(stderr, "graphics settings: %s\n", warning.c_str());
        }
    }
    if (!status.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", status.c_str());
    }
    ImGui::TextDisabled("%s", utf8(*ctx.graphics_file).c_str());
}

} // namespace

void add_graphics_panels(DebugHud& hud) {
    hud.add_panel("View/Graphics", draw_graphics_panel);
    hud.add_panel("View/Ray tracing", [](DebugContext& ctx) {
        if (!ctx.graphics || !ctx.rays) return;
        auto& r = ctx.graphics->rays;
        int mode = static_cast<int>(r.mode);
        if (ImGui::Combo("Backend", &mode, "Off\0CPU\0GPU with fallback\0"))
            r.mode = static_cast<render::RayMode>(mode);
        ImGui::BeginDisabled(r.mode == render::RayMode::Off);
        int quality = static_cast<int>(r.quality);
        if (ImGui::Combo("Quality", &quality, "Low\0Medium\0High\0"))
            r.quality = static_cast<render::RayQuality>(quality);
        ImGui::Checkbox("Dynamic sun shadows", &r.shadows);
        ImGui::Checkbox("Scene reflections", &r.reflections);
        ImGui::Checkbox("Emergency lighting", &r.emergency);
        const bool enhanced = ctx.sim.game() ? ctx.sim.view_lights().enhanced
                                             : !ctx.model_lights || ctx.model_lights->enhanced;
        if (r.emergency && !enhanced) {
            ImGui::TextDisabled("Needs the better light look (Lights)");
        }
        ImGui::Checkbox("Global illumination", &r.indirect);
        ImGui::Checkbox("Ground ambient occlusion", &r.sky_occlusion);
        ImGui::Combo("View", &ctx.rays->debug,
                     "Lit scene\0Sun visibility\0Reflection\0Diffuse bounce\0Emergency transfer\0");
        if (ctx.rays->debug == 4) ImGui::TextDisabled("Red: blocked path    Cyan: wall return");
        ImGui::Checkbox("Freeze lighting update", &ctx.rays->freeze);
        ImGui::EndDisabled();
        ImGui::SeparatorText("Last completed update");
        const auto& s = ctx.rays->stats();
        ImGui::TextUnformatted(s.name.c_str());
        if (!s.reason.empty()) ImGui::TextWrapped("CPU fallback: %s", s.reason.c_str());
        ImGui::Text("%u x %u samples    %.2f ms on worker", s.width, s.height, s.ms);
        ImGui::Text("%u instances    %u triangles    %u rays", s.instances, s.triangles, s.rays);
        ImGui::Text("Hits    Sun %u    Mirror %u    Bounce %u", s.shadow_hits, s.reflected, s.indirect);
        ImGui::Text("Surface samples    People %u    Glass %u    Water %u", s.people, s.glass, s.water);
        ImGui::Text("Emergency vehicles %u    Blocked %u    Bounces %u", s.sources, s.blocked, s.bounces);
        ImGui::Text("Vehicles with blockers %u    With wall returns %u", s.casting, s.returning);
        if (s.occlusion_tiles) ImGui::Text("Ground occlusion: %u tiles to bake", s.occlusion_tiles);
        if (ctx.rays->busy()) ImGui::TextDisabled("Tracing next update");
        ImGui::TextDisabled("Save changes in View / Graphics.");
    });
}

} // namespace oe::viewer
