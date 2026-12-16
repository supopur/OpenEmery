#include "widgets.hpp"

#include "keymap.hpp"

#include "imgui.h"
#include "imgui_internal.h" // RenderTextEllipsis

#include <algorithm>

namespace oe::editor_app {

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
