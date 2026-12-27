// View/Look: the light and colour in use (docs/modding/look.md). "Edit" holds the values of this
// moment and lets every setting be tried live; "Save" writes them as a look.toml for a mod.
#include "debug_hud.hpp"
#include "game_link.hpp"
#include "panels.hpp"
#include "scene.hpp"
#include "sim_view.hpp"

#include "oe/codec/native/look.hpp"
#include "oe/render/graphics_settings.hpp"

#include "imgui.h"

#include <cstdio>
#include <fstream>
#include <string>

namespace oe::viewer {
namespace {

bool colour_like(std::string_view name) {
    return name.find("color") != std::string_view::npos || name.find("tint") != std::string_view::npos ||
           name.find("shade") != std::string_view::npos;
}

void draw_look_panel(DebugContext& ctx) {
    LookView& look = ctx.scene.look;
    static std::string saved;

    bool editing = look.edit.has_value();
    if (ImGui::Checkbox("Edit", &editing)) {
        if (editing) {
            look.edit = look.current();
        } else {
            look.edit.reset();
        }
    }
    ImGui::SetItemTooltip("Hold these values and change them by hand");
    ImGui::SameLine();
    if (ImGui::Button("Reload")) look.reload();
    ImGui::SetItemTooltip("Files are also read again when they change");
    ImGui::SameLine();
    if (ImGui::Button("Save") && ctx.graphics_file) {
        const auto path = ctx.graphics_file->parent_path() / "look.toml";
        std::ofstream out(path, std::ios::binary);
        out << codec::native::write_look(look.current(), look.current_lut(), look.current_sky());
        const auto text = path.u8string();
        saved = out ? std::string(text.begin(), text.end()) : "could not save";
    }
    ImGui::SetItemTooltip("Write what is shown as look.toml, to copy into a mod's OpenEmery folder");
    if (!saved.empty()) ImGui::TextWrapped("%s", saved.c_str());
    if (ctx.graphics && !ctx.graphics->looks) ImGui::TextDisabled("Off in View / Graphics");

    if (const GameLink* game = ctx.sim.game()) {
        if (const auto latest = game->view().latest) {
            for (const model::LookOverride& o : latest->look_overrides) {
                if (o.param >= model::kLookParams || o.weight_at(latest->time) <= 0) continue;
                const model::LookParamInfo& info = model::kLookParamInfo[o.param];
                ImGui::Text("Script: %.*s.%.*s", static_cast<int>(info.group.size()), info.group.data(),
                            static_cast<int>(info.name.size()), info.name.data());
            }
        }
    }

    model::LookValues shown = look.edit ? *look.edit : look.current();
    std::string_view group;
    bool open = false;
    ImGui::BeginDisabled(!look.edit);
    for (std::size_t i = 0; i < model::kLookParams; ++i) {
        const model::LookParamInfo& info = model::kLookParamInfo[i];
        if (info.group != group) {
            group = info.group;
            open = ImGui::CollapsingHeader(std::string(group).c_str());
        }
        if (!open) continue;
        const std::string label = std::string(info.name) + "##" + std::string(info.group);
        float* v = shown.v[i].data();
        if (static_cast<model::LookParam>(i) == model::LookParam::Curve) {
            int choice = static_cast<int>(v[0]);
            if (ImGui::Combo(label.c_str(), &choice, "Style\0Neutral\0Photographic\0Filmic\0Linear\0")) {
                v[0] = v[1] = v[2] = static_cast<float>(choice);
            }
        } else if (info.components == 1) {
            if (ImGui::SliderFloat(label.c_str(), v, info.minimum, info.maximum, "%.3f")) v[1] = v[2] = v[0];
        } else if (colour_like(info.name)) {
            ImGui::ColorEdit3(label.c_str(), v, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
        } else {
            ImGui::SliderFloat3(label.c_str(), v, info.minimum, info.maximum, "%.3f");
        }
        ImGui::SetItemTooltip("%.*s", static_cast<int>(info.help.size()), info.help.data());
    }
    ImGui::EndDisabled();
    if (look.edit) look.edit = shown;

    if (ImGui::CollapsingHeader("Files")) {
        for (const std::string& file : look.files()) ImGui::TextWrapped("%s", file.c_str());
        for (const std::string& warning : look.warnings()) ImGui::TextWrapped("! %s", warning.c_str());
    }
}

} // namespace

void add_look_panels(DebugHud& hud) {
    hud.add_panel("View/Look", draw_look_panel);
}

} // namespace oe::viewer
