#include "widgets.hpp"

#include "icons.hpp"
#include "keymap.hpp"
#include "ui_script.hpp"

#include "oe/vfs/path.hpp"

#include "imgui.h"
#include "imgui_internal.h" // RenderTextEllipsis

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace oe::editor_app {

namespace {

const char* file_of(Icon icon) {
    switch (icon) {
    case Icon::Select: return "select_tool";
    case Icon::Move: return "move_tool";
    case Icon::Rotate: return "rotate_tool";
    case Icon::Scale: return "scale_tool";
    case Icon::Measure: return "ruler_tool";
    case Icon::Add: return "add";
    case Icon::Snap: return "magnet";
    case Icon::Follow: return "follow_terrain";
    case Icon::Grid: return "grid";
    case Icon::Environment: return "enviroment";
    case Icon::Eye: return "eye";
    case Icon::EyeOff: return "eye_off";
    case Icon::Lock: return "lock";
    case Icon::Unlock: return "unlock";
    case Icon::Dropdown: return "dropdown";
    case Icon::Terrain: return "terrain_tool";
    case Icon::Paint: return "paint_tool";
    case Icon::Road: return "road_tool";
    case Icon::Up: return "up_arrow";
    case Icon::Left: return "left_arrow";
    case Icon::Right: return "right_arrow";
    case Icon::ShapeEdit: return "shape_edit";
    case Icon::ShapeAdd: return "shape_add";
    case Icon::Extrude: return "shape_extrude";
    case Icon::Subdivide: return "shape_subdivide";
    }
    return "";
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
    draw_svg_icon(d, file_of(icon), ImVec2(at.x + side / 2, at.y + side / 2), side * kIconShare, ImGui::GetColorU32(ImGuiCol_Text));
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
    if (selected) ImGui::PushStyleColor(ImGuiCol_Header, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
    const bool clicked = ImGui::Selectable("##row", selected, ImGuiSelectableFlags_AllowDoubleClick, {0, height});
    if (selected) ImGui::PopStyleColor();
    ellipsis_text(at.x, at.y + (height - ImGui::GetTextLineHeight()) / 2, right, label);
    if (hidden) ImGui::PopStyleColor();
    return clicked;
}

bool prototype_group(const char* label, const char* mark) {
    ImGui::Separator();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    const float side = ImGui::GetFrameHeight();
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),
                                  ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - side));
    ImGui::PushID(label);
    const bool add = icon_button("##add", Icon::Add, false, side);
    ImGui::PopID();
    ui_mark(mark);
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

namespace {

// The label prop() drew last, so that tip() explains it with its field.
struct PropLabel {
    ImGuiID window = 0;
    int frame = -1;
    ImRect rect;
};
PropLabel prop_label;

bool label_hovered() {
    const ImGuiWindow* w = ImGui::GetCurrentWindow();
    return prop_label.window == w->ID && prop_label.frame == ImGui::GetFrameCount() &&
           std::abs(ImGui::GetItemRectMin().y - prop_label.rect.Min.y) < ImGui::GetFrameHeight() / 2 &&
           ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(prop_label.rect.Min, prop_label.rect.Max);
}

const ImVec4 kDanger{0.80f, 0.27f, 0.27f, 1.0f};

float label_width() {
    const float em = ImGui::GetFontSize();
    // A window that takes the size of its contents has no width to share out.
    if ((ImGui::GetCurrentWindow()->Flags & ImGuiWindowFlags_AlwaysAutoResize) != 0) {
        return 7 * em;
    }
    return std::clamp(ImGui::GetCurrentWindow()->WorkRect.GetWidth() * 0.36f, 5.0f * em, 9.0f * em);
}

} // namespace

const char* prop(const char* label, float reserve) {
    if (label[0] == '#' && label[1] == '#') {
        ImGui::SetNextItemWidth(-std::max(reserve, FLT_MIN));
        return label;
    }
    static std::string id;
    id.assign("##").append(label);
    const ImGuiWindow* w = ImGui::GetCurrentWindow();
    const float left = ImGui::GetCursorScreenPos().x;
    const float right = std::max(w->WorkRect.Min.x + label_width(), left + 2 * ImGui::GetFontSize());
    ImGui::AlignTextToFramePadding();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetFrameHeight();
    const char* end = ImGui::FindRenderedTextEnd(label);
    // The label's place in the line, so that what follows is as high as a field.
    ImGui::Dummy(ImVec2(std::max(1.0f, right - left - ImGui::GetStyle().ItemInnerSpacing.x), height));
    const float edge = right - ImGui::GetStyle().ItemInnerSpacing.x;
    const float top = at.y + ImGui::GetStyle().FramePadding.y;
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), {left, top}, {edge, top + ImGui::GetTextLineHeight()},
                              edge, label, end, nullptr);
    const bool cut = ImGui::CalcTextSize(label, end).x > edge - left;
    if (cut && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::SetTooltip("%.*s", static_cast<int>(end - label), label);
    }
    prop_label = {w->ID, ImGui::GetFrameCount(), ImRect(at, {edge, at.y + height})};
    ImGui::SameLine();
    ImGui::SetCursorScreenPos({right, at.y});
    if ((w->Flags & ImGuiWindowFlags_AlwaysAutoResize) != 0) {
        ImGui::SetNextItemWidth(13 * ImGui::GetFontSize());
    } else {
        ImGui::SetNextItemWidth(-std::max(reserve, FLT_MIN));
    }
    return id.c_str();
}

void prop_text(const char* label, const char* text) {
    prop(label);
    ImGui::AlignTextToFramePadding();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    ImGui::Dummy(ImVec2(width, ImGui::GetFrameHeight()));
    ellipsis_text(at.x, at.y + ImGui::GetStyle().FramePadding.y, at.x + width, text);
    if (ImGui::CalcTextSize(text).x > width) {
        tip(text);
    }
}

bool section(const char* title, bool open, const char* mark) {
    const bool shown = ImGui::CollapsingHeader(title, open ? ImGuiTreeNodeFlags_DefaultOpen : 0);
    if (mark) {
        ui_mark(mark);
    }
    return shown;
}

bool section(const char* title, bool open, const char* button, const char* button_tip, const char* button_mark,
             bool& pressed) {
    const bool shown = ImGui::CollapsingHeader(
        title, ImGuiTreeNodeFlags_AllowOverlap | (open ? ImGuiTreeNodeFlags_DefaultOpen : 0));
    ImGui::SameLine();
    const float at = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - button_width(button);
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), at));
    ImGui::PushID(title);
    pressed = ImGui::Button(button);
    if (button_mark) {
        ui_mark(button_mark);
    }
    if (button_tip) {
        tip(button_tip);
    }
    ImGui::PopID();
    return shown;
}

int button_row(std::initializer_list<RowButton> buttons) {
    if (buttons.size() == 0) {
        return -1;
    }
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float room = (ImGui::GetCurrentWindow()->Flags & ImGuiWindowFlags_AlwaysAutoResize) != 0
                           ? 20 * ImGui::GetFontSize()
                           : ImGui::GetContentRegionAvail().x;
    float widest = 0;
    for (const RowButton& b : buttons) {
        widest = std::max(widest, button_width(b.label));
    }
    const auto count = static_cast<int>(buttons.size());
    int columns = std::clamp(static_cast<int>((room + gap) / (widest + gap)), 1, count);
    if (columns < count) { // full lines: four buttons go two by two, not three and one
        columns = std::max(1, (count + (count + columns - 1) / columns - 1) / ((count + columns - 1) / columns));
    }
    const float width = std::floor((room - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns));
    int pressed = -1, i = 0;
    for (const RowButton& b : buttons) {
        if (i % columns != 0) {
            ImGui::SameLine();
        }
        ImGui::BeginDisabled(!b.enabled);
        if (b.danger) {
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kDanger);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, kDanger);
        }
        if (ImGui::Button(b.label, ImVec2(std::max(1.0f, width), 0))) {
            pressed = i;
        }
        if (b.danger) {
            ImGui::PopStyleColor(2);
        }
        if (b.mark) {
            ui_mark(b.mark);
        }
        if (b.tooltip) {
            tip(b.tooltip);
        }
        ImGui::EndDisabled();
        ++i;
    }
    return pressed;
}

bool wide_button(const char* label, const char* tooltip, const char* mark) {
    return button_row({{label, tooltip, mark}}) == 0;
}

int dialog_footer(const char* primary, bool enabled, const char* primary_mark, const char* cancel_mark) {
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    const float width = std::max(6 * ImGui::GetFontSize(), button_width(primary));
    const float both = 2 * width + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - both));
    const bool cancel = ImGui::Button("Cancel", ImVec2(width, 0));
    ui_mark(cancel_mark);
    ImGui::SameLine();
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool ok = ImGui::Button(primary, ImVec2(width, 0));
    ImGui::PopStyleColor();
    ui_mark(primary_mark);
    ImGui::EndDisabled();
    if (cancel || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        return -1;
    }
    return ok ? 1 : 0;
}

int save_footer(bool can_save, const char* save_mark, const char* drop_mark, const char* cancel_mark) {
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    const float width = 6 * ImGui::GetFontSize();
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kDanger);
    const bool drop = ImGui::Button("Don't save", ImVec2(width, 0));
    ImGui::PopStyleColor();
    ui_mark(drop_mark);
    ImGui::SameLine(0, 3 * ImGui::GetFontSize());
    const bool cancel = ImGui::Button("Cancel", ImVec2(width, 0));
    ui_mark(cancel_mark);
    ImGui::SameLine();
    ImGui::BeginDisabled(!can_save);
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool keep = ImGui::Button("Save", ImVec2(width, 0));
    ImGui::PopStyleColor();
    ui_mark(save_mark);
    ImGui::EndDisabled();
    return keep ? 1 : drop ? 2 : cancel || ImGui::IsKeyPressed(ImGuiKey_Escape) ? -1 : 0;
}

float plate_text(ImDrawList& draw, ImVec2 at, unsigned colour, const char* text) {
    const ImVec2 size = ImGui::CalcTextSize(text), pad = ImGui::GetStyle().FramePadding;
    draw.AddRectFilled(at, ImVec2(at.x + size.x + 2 * pad.x, at.y + size.y + 2 * pad.y), IM_COL32(24, 25, 28, 215),
                       ImGui::GetStyle().FrameRounding);
    draw.AddText(ImVec2(at.x + pad.x, at.y + pad.y), colour, text);
    return size.y + 2 * pad.y;
}

bool search_combo(const char* label, const char* preview,
                  const std::function<std::span<const std::string>()>& list,
                  std::string& chosen, const char* none) {
    // One is open at a time: they share the search.
    static std::array<char, 96> query{};
    static std::vector<std::size_t> found;
    static std::string searched;
    static std::size_t searched_of = 0;
    if (!ImGui::BeginCombo(prop(label), preview, ImGuiComboFlags_HeightLarge)) {
        return false;
    }
    bool changed = false;
    const std::span<const std::string> items = list();
    const bool appearing = ImGui::IsWindowAppearing();
    if (appearing) {
        query = {};
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool enter = ImGui::InputTextWithHint("##search", "Search", query.data(), query.size(),
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    const std::string wanted = vfs::fold_case(query.data());
    if (appearing || wanted != searched || searched_of != items.size()) {
        searched = wanted;
        searched_of = items.size();
        found.clear();
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (wanted.empty() || vfs::fold_case(items[i]).find(wanted) != std::string::npos) {
                found.push_back(i);
            }
        }
    }
    if (none && wanted.empty() && ImGui::Selectable(none)) {
        chosen.clear();
        changed = true;
    }
    if (enter && !found.empty()) {
        chosen = items[found.front()];
        changed = true;
        ImGui::CloseCurrentPopup();
    }
    ImGuiListClipper rows;
    rows.Begin(static_cast<int>(found.size()));
    while (rows.Step()) {
        for (int i = rows.DisplayStart; i < rows.DisplayEnd; ++i) {
            const std::string& item = items[found[static_cast<std::size_t>(i)]];
            ImGui::PushID(i);
            if (ImGui::Selectable(item.c_str(), item == preview)) {
                chosen = item;
                changed = true;
            }
            ImGui::PopID();
        }
    }
    if (found.empty()) {
        ImGui::TextDisabled("No matches");
    }
    ImGui::EndCombo();
    return changed;
}

void warning(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void apply_theme(float s) {
    ImGuiStyle& style = ImGui::GetStyle();
    style.FrameRounding = style.GrabRounding = style.TabRounding = 3 * s;
    style.WindowRounding = style.PopupRounding = 4 * s;
    style.ChildRounding = 3 * s;
    style.WindowBorderSize = 1;
    // Compact: the editor is used on 13-inch screens.
    style.WindowPadding = {8 * s, 6 * s};
    style.FramePadding = {6 * s, 3 * s};
    style.ItemSpacing = {6 * s, 4 * s};
    style.ItemInnerSpacing = {4 * s, 3 * s};
    style.IndentSpacing = 12 * s;
    style.ScrollbarSize = 11 * s;
    style.SeparatorTextBorderSize = 1;
    style.SeparatorTextPadding = {0, 3 * s};

    // Neutral greys, so that the picture keeps its colours, and one accent for what is on.
    const auto grey = [](int v, float a = 1) {
        return ImVec4(static_cast<float>(v) / 255, static_cast<float>(v + 1) / 255, static_cast<float>(v + 4) / 255, a);
    };
    const ImVec4 accent{0.20f, 0.47f, 0.84f, 1}, accent_dim{0.20f, 0.47f, 0.84f, 0.55f};
    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = ImVec4(1, 1, 1, 1);
    c[ImGuiCol_TextDisabled] = ImVec4(1, 1, 1, 1);
    c[ImGuiCol_WindowBg] = grey(34);
    c[ImGuiCol_ChildBg] = grey(34, 0);
    c[ImGuiCol_PopupBg] = grey(28, 0.98f);
    c[ImGuiCol_Border] = grey(58);
    c[ImGuiCol_FrameBg] = grey(22);
    c[ImGuiCol_FrameBgHovered] = grey(48);
    c[ImGuiCol_FrameBgActive] = grey(56);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = grey(24);
    c[ImGuiCol_MenuBarBg] = grey(24);
    c[ImGuiCol_ScrollbarBg] = grey(34, 0);
    c[ImGuiCol_ScrollbarGrab] = grey(72);
    c[ImGuiCol_ScrollbarGrabHovered] = grey(92);
    c[ImGuiCol_ScrollbarGrabActive] = grey(110);
    c[ImGuiCol_CheckMark] = ImVec4(0.42f, 0.67f, 1, 1);
    c[ImGuiCol_SliderGrab] = accent;
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.42f, 0.67f, 1, 1);
    c[ImGuiCol_Button] = grey(60);
    c[ImGuiCol_ButtonHovered] = grey(80);
    c[ImGuiCol_ButtonActive] = accent;
    c[ImGuiCol_Header] = grey(50);
    c[ImGuiCol_HeaderHovered] = grey(66);
    c[ImGuiCol_HeaderActive] = accent_dim;
    c[ImGuiCol_Separator] = grey(58);
    c[ImGuiCol_SeparatorHovered] = accent_dim;
    c[ImGuiCol_SeparatorActive] = accent;
    c[ImGuiCol_ResizeGrip] = grey(60, 0.4f);
    c[ImGuiCol_ResizeGripHovered] = accent_dim;
    c[ImGuiCol_ResizeGripActive] = accent;
    c[ImGuiCol_Tab] = c[ImGuiCol_TabDimmed] = grey(24);
    c[ImGuiCol_TabHovered] = grey(66);
    c[ImGuiCol_TabSelected] = c[ImGuiCol_TabDimmedSelected] = grey(46);
    c[ImGuiCol_TabSelectedOverline] = accent;
    c[ImGuiCol_TabDimmedSelectedOverline] = grey(46, 0);
    c[ImGuiCol_DockingPreview] = accent_dim;
    c[ImGuiCol_DockingEmptyBg] = grey(20);
    c[ImGuiCol_TableHeaderBg] = grey(46);
    c[ImGuiCol_TableBorderStrong] = c[ImGuiCol_TableBorderLight] = grey(54);
    c[ImGuiCol_TableRowBgAlt] = grey(255, 0.025f);
    c[ImGuiCol_TextSelectedBg] = accent_dim;
    c[ImGuiCol_NavCursor] = accent;

    // The system's own interface font: narrower and easier to read than the built-in one, which stays
    // where none is found. Load it once per ImGui context so changing UI scale does not add duplicates.
    static ImGuiContext* font_context = nullptr;
    if (font_context != ImGui::GetCurrentContext()) {
        font_context = ImGui::GetCurrentContext();
        std::vector<std::filesystem::path> fonts;
#if defined(_WIN32)
        const char* windir = std::getenv("WINDIR");
        fonts.push_back(std::filesystem::path(windir ? windir : "C:\\Windows") / "Fonts" / "segoeui.ttf");
#elif defined(__APPLE__)
        fonts = {"/System/Library/Fonts/SFNS.ttf", "/System/Library/Fonts/Supplemental/Arial.ttf"};
#else
        fonts = {"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf",
                 "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
                 "/usr/share/fonts/dejavu/DejaVuSans.ttf"};
#endif
        ImGuiIO& io = ImGui::GetIO();
        for (const auto& path : fonts) {
            std::error_code missing;
            if (!std::filesystem::is_regular_file(path, missing)) {
                continue;
            }
            const std::u8string name = path.u8string();
            if (ImFont* font = io.Fonts->AddFontFromFileTTF(reinterpret_cast<const char*>(name.c_str()))) {
                io.FontDefault = font;
                style.FontSizeBase = 14;
                break;
            }
        }
    }
}

void apply_ui_scale(float ui_scale) {
    ui_scale = std::clamp(ui_scale, 0.5f, 3.0f);
    ImGuiStyle& style = ImGui::GetStyle();
    const float dpi = style.FontScaleDpi > 0 ? style.FontScaleDpi : 1.0f;
    const float base_font = style.FontSizeBase;
    ImGuiStyle fresh;
    fresh.FontScaleDpi = dpi;
    fresh.FontSizeBase = base_font;
    fresh.FontScaleMain = ui_scale;
    fresh.ScaleAllSizes(dpi * ui_scale);
    style = fresh;
    apply_theme(dpi * ui_scale);
}

void tip(const char* text) {
    if (!text || !*text) return;
    if ((ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled) ||
         label_hovered()) &&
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
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kDanger);
    const bool pressed = ImGui::Button("x");
    ImGui::PopStyleColor(2);
    tip(tooltip);
    return pressed;
}

} // namespace oe::editor_app
