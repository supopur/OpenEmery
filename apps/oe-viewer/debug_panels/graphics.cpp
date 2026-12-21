// View/Graphics: the tier and every field of render::GraphicsSettings (docs/graphics-plan.md
// section 2). The fields are drawn from visit_graphics_fields, so a stage that adds one to the
// settings gets its control here without touching this file. The panel only changes the settings;
// main.cpp applies them to the scene every frame, the same way the command line flags do.

#include "debug_hud.hpp"
#include "panels.hpp"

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

const char* group_title(const char* group) {
    const std::string_view g = group;
    if (g == "anti_aliasing") return "Edges";
    if (g == "shadows") return "Shadows";
    if (g == "lights") return "Lights";
    if (g == "water") return "Water";
    if (g == "fire") return "Fire";
    if (g == "picking") return "Picking";
    if (g == "night_windows") return "Night windows";
    return group; // a stage's new group shows under its key until it is named here
}

// Draws a control for each field; `changed` says whether any was edited.
struct PanelVisitor {
    bool changed = false;
    const char* last_group = nullptr;

    void head(const render::GraphicsField& f) {
        if (!last_group || std::strcmp(last_group, f.group) != 0) {
            last_group = f.group;
            ImGui::SeparatorText(group_title(f.group));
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
        if (ImGui::Combo(f.label, &i, names.data(), static_cast<int>(names.size()))) {
            value = static_cast<E>(i);
            changed = true;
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
            g = render::GraphicsSettings::for_tier(tier);
        }
        if (current) {
            ImGui::PopStyleColor();
        }
    }
    help_marker("Low: SMAA alone, today's cost. Medium and up add MSAA. Ultra spends about 4 ms more.");
    if (g.is_custom()) {
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.4f, 1), "Custom: differs from %s", render::to_string(g.tier));
        ImGui::SameLine();
        if (ImGui::SmallButton("Reset to tier")) {
            g = render::GraphicsSettings::for_tier(g.tier);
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

    graphics_controls(g);
    if (ctx.config && g.anti_aliasing.msaa_samples != ctx.config->msaa_samples) {
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1), "MSAA x%u needs a restart (this run: x%u)",
                           g.anti_aliasing.msaa_samples, ctx.config->msaa_samples);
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
}

} // namespace oe::viewer
