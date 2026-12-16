#pragma once
// The editor's hotkeys, in one table: the plan's "Modern" preset (docs/editor-plan.md 4.2).
// A new action is a value of Action and a line in kModernKeys; a "Classic" preset is a second table.
// The mouse and fly keys of the viewport are not actions (editor_app.cpp "control_camera").

#include "imgui.h"

#include <string>

namespace oe::editor_app {

enum class Action {
    Save,
    Undo,
    Redo,
    Delete,
    FrameSelection,
    FrameAll,
    ResetLayout,
    Quit,
    // Of an open map.
    Cut,
    Copy,
    Paste,
    Duplicate,
    SelectAll,
    PreviousObject,
    NextObject,
    ToolSelect,
    ToolMove,
    ToolRotate,
    ToolScale,
    LocalSpace,
    SnapGrid,
    ShowGrid,
    FollowGround,
    Measure,
    Place,
    DropToSurface,
    Hide,
    UnhideAll,
    Lock,
    Group,
    Ungroup,
    AlignMinX,
    AlignCenterX,
    AlignMaxX,
    AlignMinY,
    AlignCenterY,
    AlignMaxY,
    AlignMinZ,
    AlignCenterZ,
    AlignMaxZ,
    DistributeX,
    DistributeY,
    DistributeZ,
    DistributeGapsX,
    DistributeGapsY,
    DistributeGapsZ,
    // Of the light editor.
    Mirror,
    Deselect,
    Palette
};

struct KeyBinding {
    Action action;
    ImGuiKeyChord chord; // ImGuiMod_Ctrl is Cmd on macOS; 0: no key, menus and the search only
    const char* label;   // in menus
};

// An action may have several lines; menus show the first.
inline constexpr KeyBinding kModernKeys[] = {
    {Action::Save, ImGuiMod_Ctrl | ImGuiKey_S, "Save"},
    {Action::Undo, ImGuiMod_Ctrl | ImGuiKey_Z, "Undo"},
    {Action::Redo, ImGuiMod_Ctrl | ImGuiKey_Y, "Redo"},
    {Action::Redo, ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, "Redo"},
    {Action::Cut, ImGuiMod_Ctrl | ImGuiKey_X, "Cut"},
    {Action::Copy, ImGuiMod_Ctrl | ImGuiKey_C, "Copy"},
    {Action::Paste, ImGuiMod_Ctrl | ImGuiKey_V, "Paste"},
    {Action::Duplicate, ImGuiMod_Ctrl | ImGuiKey_D, "Duplicate"},
    {Action::Delete, ImGuiKey_Delete, "Delete"},
    {Action::Delete, ImGuiKey_Backspace, "Delete"}, // a MacBook has no other
    {Action::SelectAll, ImGuiMod_Ctrl | ImGuiKey_A, "Select all"},
    {Action::PreviousObject, ImGuiKey_Comma, "Previous object"},
    {Action::NextObject, ImGuiKey_Period, "Next object"},
    {Action::ToolSelect, ImGuiKey_Q, "Select tool"},
    {Action::ToolMove, ImGuiKey_W, "Move tool"},
    {Action::ToolRotate, ImGuiKey_E, "Rotate tool"},
    {Action::ToolScale, ImGuiKey_R, "Scale tool"},
    {Action::LocalSpace, ImGuiKey_X, "Local or world axes"},
    {Action::SnapGrid, ImGuiKey_G, "Snap to grid"},
    {Action::ShowGrid, ImGuiMod_Shift | ImGuiKey_G, "Show grid"},
    {Action::FollowGround, ImGuiKey_B, "Follow ground"},
    {Action::Measure, ImGuiKey_M, "Measure"},
    {Action::Place, ImGuiKey_P, "Place the browser's prototype"},
    {Action::DropToSurface, ImGuiKey_End, "Drop to surface"},
    {Action::Hide, ImGuiKey_H, "Hide"},
    {Action::UnhideAll, ImGuiMod_Alt | ImGuiKey_H, "Unhide all"},
    {Action::Lock, ImGuiKey_L, "Lock or unlock"},
    {Action::Group, ImGuiMod_Ctrl | ImGuiKey_G, "Group"},
    {Action::Ungroup, ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_G, "Ungroup"},
    {Action::AlignMinX, 0, "Align west sides (X min)"},
    {Action::AlignCenterX, 0, "Align middles along X"},
    {Action::AlignMaxX, 0, "Align east sides (X max)"},
    {Action::AlignMinY, 0, "Align south sides (Y min)"},
    {Action::AlignCenterY, 0, "Align middles along Y"},
    {Action::AlignMaxY, 0, "Align north sides (Y max)"},
    {Action::AlignMinZ, 0, "Align bottoms (Z min)"},
    {Action::AlignCenterZ, 0, "Align middles along Z"},
    {Action::AlignMaxZ, 0, "Align tops (Z max)"},
    {Action::DistributeX, 0, "Distribute middles along X"},
    {Action::DistributeY, 0, "Distribute middles along Y"},
    {Action::DistributeZ, 0, "Distribute middles along Z"},
    {Action::DistributeGapsX, 0, "Distribute with even gaps along X"},
    {Action::DistributeGapsY, 0, "Distribute with even gaps along Y"},
    {Action::DistributeGapsZ, 0, "Distribute with even gaps along Z"},
    {Action::FrameSelection, ImGuiKey_F, "Frame selection"},
    {Action::FrameAll, ImGuiMod_Shift | ImGuiKey_F, "Frame all"},
    {Action::Mirror, ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_D, "Mirror"},
    {Action::Deselect, ImGuiKey_Escape, "Deselect"},
    {Action::Palette, ImGuiKey_Space, "Search..."},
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
    if (chord == 0) {
        return {};
    }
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
