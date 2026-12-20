#include "widgets.hpp"

#include "keymap.hpp"
#include "ui_script.hpp"

#include "imgui.h"
#include "imgui_internal.h" // RenderTextEllipsis

#include <algorithm>

namespace oe::editor_app {

bool map_layer_header(const char* label, std::size_t count, bool open, bool& shown, const char* tooltip) {
    const bool toggle = ImGui::ArrowButton("open", open ? ImGuiDir_Down : ImGuiDir_Right);
    ui_mark(std::string("outliner.layer.") + label);
    ImGui::SameLine();
    ImGui::Checkbox("##shown", &shown);
    ui_mark(std::string("outliner.shown.") + label);
    ImGui::SetItemTooltip("%s", tooltip);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s (%zu)", label, count);
    return toggle;
}

bool object_flags(bool& shown, bool& locked, bool primary) {
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(1, 1));
    const bool visibility = ImGui::Checkbox("##visible", &shown);
    ImGui::SetItemTooltip("Visible");
    if (primary) ui_mark("outliner.visible");
    ImGui::SameLine(0, 2);
    const bool lock = ImGui::Checkbox("##locked", &locked);
    ImGui::SetItemTooltip("Locked");
    if (primary) ui_mark("outliner.locked");
    ImGui::PopStyleVar();
    ImGui::SameLine();
    return visibility || lock;
}

bool map_row(const char* label, bool selected, bool hidden) {
    if (hidden) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    const auto at = ImGui::GetCursorScreenPos();
    const float right = at.x + ImGui::GetContentRegionAvail().x;
    const float height = ImGui::GetFrameHeight();
    const bool clicked = ImGui::Selectable("##row", selected, ImGuiSelectableFlags_AllowDoubleClick, {0, height});
    ellipsis_text(at.x, at.y + (height - ImGui::GetTextLineHeight()) / 2, right, label);
    if (hidden) ImGui::PopStyleColor();
    return clicked;
}

bool prototype_group(const char* label, const char* mark) {
    ImGui::Separator();
    const bool add = ImGui::SmallButton("+");
    ui_mark(mark);
    ImGui::SameLine();
    ImGui::TextUnformatted(label);
    return add;
}

bool prototype_row(const char* label, bool selected, bool hidden) {
    if (hidden) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    const bool clicked = ImGui::Selectable(*label ? label : "(unnamed)", selected);
    if (hidden) ImGui::PopStyleColor();
    return clicked;
}

void ellipsis_text(float left, float top, float right, const char* text) {
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), {left, top},
                              {right, top + ImGui::GetTextLineHeight()}, right, text, nullptr, nullptr);
}

void tip(const char* text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled) &&
        ImGui::BeginTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 22);
        ImGui::TextUnformatted(platform_keys(text).c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void help(const char* text) {
    same_line_if_fits(ImGui::CalcTextSize("(?)").x);
    ImGui::TextDisabled("(?)");
    tip(text);
}

void same_line_if_fits(float width) {
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    // A window that takes the size of its contents has room for whatever is put into it.
    if ((ImGui::GetCurrentWindow()->Flags & ImGuiWindowFlags_AlwaysAutoResize) != 0 ||
        ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right) {
        ImGui::SameLine();
    }
}

float button_width(const char* label) {
    return ImGui::CalcTextSize(label, nullptr, true).x + 2 * ImGui::GetStyle().FramePadding.x;
}

float checkbox_width(const char* label) {
    return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
           ImGui::CalcTextSize(label, nullptr, true).x;
}

float remove_button_width() {
    return button_width("x") + ImGui::GetStyle().ItemSpacing.x;
}

bool remove_button(const char* tooltip) {
    ImGui::SameLine();
    const float at = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - button_width("x");
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), at));
    const bool pressed = ImGui::SmallButton("x");
    tip(tooltip);
    return pressed;
}

} // namespace oe::editor_app
