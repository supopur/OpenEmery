#include "widgets.hpp"

#include "keymap.hpp"
#include "ui_script.hpp"

#include "imgui.h"
#include "imgui_internal.h" // RenderTextEllipsis

#include <algorithm>
#include <cmath>

namespace oe::editor_app {

namespace {

void draw_icon(ImDrawList& d, Icon icon, ImVec2 c, float r, ImU32 col) {
    const float t = std::max(1.0f, r * 0.17f);
    const auto p = [&](float x, float y) { return ImVec2(c.x + x * r, c.y + y * r); };
    const auto line = [&](float x0, float y0, float x1, float y1) { d.AddLine(p(x0, y0), p(x1, y1), col, t); };
    const auto box = [&](float x0, float y0, float x1, float y1) { d.AddRect(p(x0, y0), p(x1, y1), col, 0, 0, t); };
    const auto head = [&](float x, float y, float dx, float dy) { // a filled arrow head pointing (dx, dy)
        d.AddTriangleFilled(p(x + dx * 0.34f, y + dy * 0.34f), p(x - dy * 0.27f, y + dx * 0.27f),
                            p(x + dy * 0.27f, y - dx * 0.27f), col);
    };
    switch (icon) {
    case Icon::Select: {
        const ImVec2 q[] = {p(-0.5f, -0.85f), p(0.65f, 0.2f), p(0.05f, 0.25f), p(-0.5f, 0.75f)};
        d.AddPolyline(q, 4, col, ImDrawFlags_Closed, t);
        line(0.05f, 0.25f, 0.4f, 0.85f);
        break;
    }
    case Icon::Move:
        line(-0.65f, 0, 0.65f, 0), line(0, -0.65f, 0, 0.65f);
        head(0.65f, 0, 1, 0), head(-0.65f, 0, -1, 0), head(0, 0.65f, 0, 1), head(0, -0.65f, 0, -1);
        break;
    case Icon::Rotate:
        d.PathArcTo(c, r * 0.7f, -0.6f, 4.4f, 24);
        d.PathStroke(col, 0, t);
        head(0.58f, -0.4f, 0.55f, 0.83f);
        break;
    case Icon::Scale:
        box(-0.8f, 0.05f, -0.05f, 0.8f);
        line(-0.05f, 0.05f, 0.6f, -0.6f);
        head(0.55f, -0.55f, 0.71f, -0.71f);
        break;
    case Icon::Measure:
        d.AddQuad(p(-0.9f, 0.4f), p(0.4f, -0.9f), p(0.9f, -0.4f), p(-0.4f, 0.9f), col, t);
        for (int i = 0; i < 3; ++i) {
            const float x = -0.45f + 0.4f * static_cast<float>(i);
            line(x, -x - 0.45f, x + 0.22f, -x - 0.23f);
        }
        break;
    case Icon::Add:
        line(-0.7f, 0, 0.7f, 0), line(0, -0.7f, 0, 0.7f);
        break;
    case Icon::Snap: // a magnet
        d.PathArcTo(p(0, 0.1f), r * 0.6f, 0, 3.1416f, 16);
        d.PathStroke(col, 0, t * 1.8f);
        d.AddLine(p(-0.6f, 0.12f), p(-0.6f, -0.7f), col, t * 1.8f);
        d.AddLine(p(0.6f, 0.12f), p(0.6f, -0.7f), col, t * 1.8f);
        break;
    case Icon::Follow: // an object sitting on a hill
        d.AddBezierCubic(p(-0.9f, 0.7f), p(-0.3f, 0.0f), p(0.3f, 0.0f), p(0.9f, 0.7f), col, t);
        box(-0.3f, -0.6f, 0.3f, 0.05f);
        break;
    case Icon::Grid:
        for (int i = -1; i <= 1; ++i) {
            const float v = 0.42f * static_cast<float>(i);
            line(v, -0.75f, v, 0.75f), line(-0.75f, v, 0.75f, v);
        }
        break;
    case Icon::Environment: // the sun
        d.AddCircle(c, r * 0.36f, col, 16, t);
        for (int i = 0; i < 8; ++i) {
            const float a = 0.7854f * static_cast<float>(i);
            line(std::cos(a) * 0.6f, std::sin(a) * 0.6f, std::cos(a) * 0.9f, std::sin(a) * 0.9f);
        }
        break;
    case Icon::Eye:
    case Icon::EyeOff:
        d.AddBezierQuadratic(p(-0.9f, 0), p(0, -0.95f), p(0.9f, 0), col, t);
        d.AddBezierQuadratic(p(-0.9f, 0), p(0, 0.95f), p(0.9f, 0), col, t);
        d.AddCircleFilled(c, r * 0.22f, col);
        if (icon == Icon::EyeOff) {
            line(-0.7f, 0.7f, 0.7f, -0.7f);
        }
        break;
    case Icon::Lock:
    case Icon::Unlock:
        d.AddRectFilled(p(-0.55f, -0.05f), p(0.55f, 0.75f), col, r * 0.1f);
        d.PathArcTo(p(icon == Icon::Lock ? 0.0f : 0.45f, -0.3f), r * 0.34f, 3.1416f, 6.2832f, 12);
        d.PathStroke(col, 0, t);
        line(icon == Icon::Lock ? -0.34f : 0.11f, -0.3f, icon == Icon::Lock ? -0.34f : 0.11f, -0.05f);
        if (icon == Icon::Lock) {
            line(0.34f, -0.3f, 0.34f, -0.05f);
        }
        break;
    case Icon::Object:
        box(-0.6f, -0.6f, 0.6f, 0.6f);
        line(-0.85f, -0.35f, -0.85f, -0.85f), line(-0.85f, -0.85f, -0.35f, -0.85f);
        line(0.85f, 0.35f, 0.85f, 0.85f), line(0.85f, 0.85f, 0.35f, 0.85f);
        break;
    case Icon::Map: {
        const ImVec2 q[] = {p(-0.85f, -0.6f), p(-0.28f, -0.8f), p(0.28f, -0.55f), p(0.85f, -0.75f),
                            p(0.85f, 0.6f),   p(0.28f, 0.8f),   p(-0.28f, 0.55f), p(-0.85f, 0.75f)};
        d.AddPolyline(q, 8, col, ImDrawFlags_Closed, t);
        line(-0.28f, -0.8f, -0.28f, 0.55f), line(0.28f, -0.55f, 0.28f, 0.8f);
        break;
    }
    case Icon::Terrain: // two hills
        line(-0.9f, 0.55f, -0.3f, -0.45f), line(-0.3f, -0.45f, 0.1f, 0.2f);
        line(0.1f, 0.2f, 0.4f, -0.2f), line(0.4f, -0.2f, 0.9f, 0.55f), line(-0.9f, 0.55f, 0.9f, 0.55f);
        break;
    case Icon::Road: // two kerbs running away, and the middle line
        line(-0.85f, 0.85f, -0.35f, -0.85f), line(0.85f, 0.85f, 0.35f, -0.85f);
        line(0, -0.75f, 0, -0.45f), line(0, -0.15f, 0, 0.2f), line(0, 0.5f, 0, 0.85f);
        break;
    case Icon::History:
        d.AddCircle(c, r * 0.75f, col, 24, t);
        line(0, -0.45f, 0, 0), line(0, 0, 0.35f, 0.2f);
        break;
    case Icon::Dropdown:
        d.AddTriangleFilled(p(-0.45f, -0.2f), p(0.45f, -0.2f), p(0, 0.35f), col);
        break;
    }
}

} // namespace

bool icon_button(const char* id, Icon icon, bool on, float size) {
    const float side = size > 0 ? size : ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(side, side));
    ImDrawList& d = *ImGui::GetWindowDrawList();
    const ImGuiCol fill = ImGui::IsItemActive() || on ? ImGuiCol_ButtonActive
                          : ImGui::IsItemHovered()    ? ImGuiCol_ButtonHovered
                                                      : ImGuiCol_Button;
    d.AddRectFilled(at, ImVec2(at.x + side, at.y + side), ImGui::GetColorU32(fill), ImGui::GetStyle().FrameRounding);
    draw_icon(d, icon, ImVec2(at.x + side / 2, at.y + side / 2), side * 0.34f, ImGui::GetColorU32(ImGuiCol_Text));
    return pressed;
}

bool toggle_button(const char* label, bool on) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(on ? ImGuiCol_ButtonActive : ImGuiCol_FrameBg));
    if (!on) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    }
    const bool pressed = ImGui::Button(label);
    ImGui::PopStyleColor(on ? 1 : 2);
    return pressed;
}

bool map_layer_header(const char* label, std::size_t count, bool open, bool& shown, const char* tooltip) {
    const bool toggle = ImGui::ArrowButton("open", open ? ImGuiDir_Down : ImGuiDir_Right);
    ui_mark(std::string("outliner.layer.") + label);
    ImGui::SameLine();
    if (icon_button("##shown", shown ? Icon::Eye : Icon::EyeOff)) {
        shown = !shown;
    }
    ui_mark(std::string("outliner.shown.") + label);
    ImGui::SetItemTooltip("%s", tooltip);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s (%zu)", label, count);
    return toggle;
}

bool object_flags(bool& shown, bool& locked, bool primary) {
    const float side = ImGui::GetFrameHeight();
    bool changed = false;
    if (icon_button("##visible", shown ? Icon::Eye : Icon::EyeOff, false, side)) {
        shown = !shown, changed = true;
    }
    ImGui::SetItemTooltip("Visible");
    if (primary) ui_mark("outliner.visible");
    ImGui::SameLine(0, 2);
    if (icon_button("##locked", locked ? Icon::Lock : Icon::Unlock, false, side)) {
        locked = !locked, changed = true;
    }
    ImGui::SetItemTooltip("Locked");
    if (primary) ui_mark("outliner.locked");
    ImGui::SameLine();
    return changed;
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
