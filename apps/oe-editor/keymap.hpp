#pragma once
// The editor's hotkeys, in one table: the plan's "Modern" preset (docs/editor-plan.md 4.2).
// A new action is a value of Action and a line in kModernKeys; a "Classic" preset is a second table.
// The mouse and fly keys of the viewport are not actions (editor_app.cpp "control_camera").

#include "imgui.h"

#include <string>

namespace oe::editor_app {

enum class Action { Save, Undo, Redo, Delete, FrameSelection, FrameAll, ResetLayout, Quit };

struct KeyBinding {
    Action action;
    ImGuiKeyChord chord; // ImGuiMod_Ctrl is Cmd on macOS
    const char* label;   // in menus
};

// An action may have several lines; menus show the first.
inline constexpr KeyBinding kModernKeys[] = {
    {Action::Save, ImGuiMod_Ctrl | ImGuiKey_S, "Save"},
    {Action::Undo, ImGuiMod_Ctrl | ImGuiKey_Z, "Undo"},
    {Action::Redo, ImGuiMod_Ctrl | ImGuiKey_Y, "Redo"},
    {Action::Redo, ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, "Redo"},
    {Action::Delete, ImGuiKey_Delete, "Delete"},
    {Action::FrameSelection, ImGuiKey_F, "Frame selection"},
    {Action::FrameAll, ImGuiMod_Shift | ImGuiKey_F, "Frame all"},
    {Action::ResetLayout, ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_R, "Reset layout"},
    {Action::Quit, ImGuiMod_Ctrl | ImGuiKey_Q, "Quit"},
};

inline const KeyBinding& binding(Action action) {
    for (const auto& b : kModernKeys) {
        if (b.action == action) {
            return b;
        }
    }
    return kModernKeys[0]; // unreachable while every action has a line
}

// "Cmd+Shift+R": what a menu shows beside the action.
inline std::string key_text(ImGuiKeyChord chord) {
    std::string out;
    if (chord & ImGuiMod_Ctrl) {
        out += ImGui::GetIO().ConfigMacOSXBehaviors ? "Cmd+" : "Ctrl+";
    }
    if (chord & ImGuiMod_Shift) {
        out += "Shift+";
    }
    if (chord & ImGuiMod_Alt) {
        out += "Alt+";
    }
    return out + ImGui::GetKeyName(static_cast<ImGuiKey>(chord & ~ImGuiMod_Mask_));
}

} // namespace oe::editor_app
