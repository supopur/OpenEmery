#pragma once
// The keys and buttons of a running transform (editor::ModalTransform), and the line of the axis it
// is held to. While one runs, the application's hotkeys are off and these have the keyboard.

#include "oe/editor/modal.hpp"

#include "imgui.h"

#include <vector>

namespace oe::editor_app {

// Shared by maps, vehicle attachments and lights.
enum class Action;
bool transform_action(Action action, editor::Tool& tool, bool& local);
// The four tool buttons of the column over the viewport, and the axes' choice of its header.
// True when one was pressed; `active`: whether the chosen one is marked.
bool transform_shelf(editor::Tool& selected, float size, bool active = true);
void space_combo(bool& local);
float transform_pixels();
Mat3 transform_axes(const Mat3& rotation);
void draw_world_line(ImDrawList& draw, Vec2 from, const editor::PickView& view,
                     const std::vector<Vec3>& points, bool closed, ImU32 color, float width,
                     std::vector<std::pair<Vec2, Vec2>>& segments);
void draw_transform_gizmo(ImDrawList& draw, Vec2 from, const editor::PickView& view,
                          const editor::Gizmo& gizmo, editor::Tool tool, editor::Handle active);

enum class ModalInput : std::uint8_t { Running, Confirm, Cancel };

// This frame's keys, into the transform.
inline ModalInput modal_input(editor::ModalTransform& modal) {
    const ImGuiIO& io = ImGui::GetIO();
    const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); };
    if (pressed(ImGuiKey_Escape) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        return ModalInput::Cancel;
    }
    if (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter) ||
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        return ModalInput::Confirm;
    }
    for (int a = 0; a < 3; ++a) {
        if (pressed(static_cast<ImGuiKey>(ImGuiKey_X + a))) {
            modal.constrain(a, io.KeyShift);
        }
    }
    for (int d = 0; d <= 9; ++d) {
        if (pressed(static_cast<ImGuiKey>(ImGuiKey_0 + d)) ||
            pressed(static_cast<ImGuiKey>(ImGuiKey_Keypad0 + d))) {
            modal.type(static_cast<char>('0' + d));
        }
    }
    if (pressed(ImGuiKey_Period) || pressed(ImGuiKey_Comma) || pressed(ImGuiKey_KeypadDecimal)) {
        modal.type('.');
    }
    if (pressed(ImGuiKey_Minus) || pressed(ImGuiKey_KeypadSubtract)) {
        modal.type('-');
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) {
        modal.erase();
    }
    return ModalInput::Running;
}

// The axis or axes it is held to, through the pivot, in Blender's colours.
inline void draw_modal_axes(ImDrawList& draw, Vec2 from, const editor::PickView& view,
                            const editor::ModalTransform& modal) {
    if (modal.axis() < 0) {
        return;
    }
    static constexpr ImU32 kColors[] = {IM_COL32(235, 70, 70, 230), IM_COL32(110, 200, 60, 230),
                                        IM_COL32(70, 130, 250, 230)};
    const float length = editor::gizmo_size(view, modal.pivot(), 4000);
    std::vector<std::pair<Vec2, Vec2>> segments;
    for (int a = 0; a < 3; ++a) {
        if ((a == modal.axis()) == modal.plane()) {
            continue;
        }
        const Vec3 d = modal.axis_direction(a);
        const Vec3 p = modal.pivot();
        const Vec3 low{p.x - d.x * length, p.y - d.y * length, p.z - d.z * length};
        const Vec3 high{p.x + d.x * length, p.y + d.y * length, p.z + d.z * length};
        // In pieces: a line reaching behind the camera would be left out whole.
        constexpr int kPieces = 64;
        std::vector<Vec3> points;
        for (int i = 0; i <= kPieces; ++i) {
            const float t = static_cast<float>(i) / kPieces;
            points.push_back(
                {low.x + (high.x - low.x) * t, low.y + (high.y - low.y) * t, low.z + (high.z - low.z) * t});
        }
        editor::screen_segments(view, points, false, segments);
        for (const auto& [s, e] : segments) {
            draw.AddLine(ImVec2(from.x + s.x, from.y + s.y), ImVec2(from.x + e.x, from.y + e.y), kColors[a],
                         1.5f);
        }
    }
}

} // namespace oe::editor_app
