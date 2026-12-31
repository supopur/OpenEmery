#pragma once
// Small pieces shared by the light editor's panels.

#include "widgets.hpp"

#include "oe/core/math.hpp"
#include "oe/model/light.hpp"

#include "imgui.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace oe::editor_app {

inline constexpr model::Color8 kDefaultLightColor{40, 90, 255, 255};

inline bool contains(const std::vector<std::string>& list, const std::string& name) {
    return std::find(list.begin(), list.end(), name) != list.end();
}

inline void set_member(std::vector<std::string>& list, const std::string& name, bool member) {
    if (member && !contains(list, name)) {
        list.push_back(name);
    } else if (!member) {
        std::erase(list, name);
    }
}

inline std::string joined(const std::vector<std::string>& list) {
    std::string out;
    for (const std::string& s : list) {
        out += out.empty() ? s : ", " + s;
    }
    return out;
}

// The opacity stays.
inline bool color_field(const char* label, model::Color8& color) {
    float v[3] = {color.r / 255.0f, color.g / 255.0f, color.b / 255.0f};
    if (!ImGui::ColorEdit3(prop(label), v, ImGuiColorEditFlags_NoInputs)) {
        return false;
    }
    const auto byte = [](float x) {
        return static_cast<std::uint8_t>(std::clamp(x, 0.0f, 1.0f) * 255 + 0.5f);
    };
    color = {byte(v[0]), byte(v[1]), byte(v[2]), color.a};
    return true;
}

// A small square of the colour, before a row's name.
inline void color_swatch(model::Color8 c) {
    const float side = ImGui::GetFontSize() * 0.8f;
    ImGui::ColorButton("##color", ImVec4(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, 1),
                       ImGuiColorEditFlags_NoTooltip, ImVec2(side, side));
    ImGui::SameLine();
}

inline bool position_field(Vec3& position) {
    float v[3] = {position.x, position.y, position.z};
    if (!ImGui::DragFloat3(prop("Position"), v, 0.5f, 0, 0, "%.1f")) {
        return false;
    }
    position = {v[0], v[1], v[2]};
    return true;
}

} // namespace oe::editor_app
