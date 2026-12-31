#pragma once
// The editor's hotkeys, in one table: the plan's "Modern" preset (docs/editor-plan.md 4.2).
// A new action is a value of Action and a line in kModernKeys; a "Classic" preset is a second table.
// The viewport's mouse, touchpad and fly keys are not actions (oe/editor/viewport_controller.hpp).

#include "imgui.h"

#include <string>
#include <string_view>
#include <utility>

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
    ModalGrab,
    ModalRotate,
    ModalScale,
    DuplicateGrab,
    SidePanel,
    LocalSpace,
    SnapGrid,
    ShowGrid,
    FollowGround,
    Measure,
    Place,
    // Draw a new area, line or point (docs/editor.md "Map areas"); the keys are the original editor's.
    DrawTrigger,
    DrawVirtualObject,
    DrawLiquid,
    DrawSound,
    DrawDetail,
    DrawStopping,
    DrawPath,
    DrawStreet,
    DrawSpawn,
    DrawWaiting,
    DrawFire,
    DrawDecal,
    DrawBridge,
    MapProperties,
    DrawEntry,
    DrawExit,
    DrawCamera,
    DrawStartCamera,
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
    EditShapes,
    Extrude,
    Subdivide,
    Flatten,
    // Of the viewport.
    ViewFront,
    ViewBack,
    ViewRight,
    ViewLeft,
    ViewTop,
    ViewBottom,
    ViewOpposite,
    ViewOrtho,
    OrbitLeft,
    OrbitRight,
    OrbitUp,
    OrbitDown,
    ZoomIn,
    ZoomOut,
    Fly,
    NewPrototype,
    Palette,
    Roads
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
    {Action::Delete, ImGuiKey_X, "Delete"},
    {Action::Delete, ImGuiKey_Delete, "Delete"},
    {Action::Delete, ImGuiKey_Backspace, "Delete"}, // the Delete key of Mac laptops
    {Action::Delete, ImGuiMod_Ctrl | ImGuiKey_Backspace, "Delete"},
    {Action::SelectAll, ImGuiKey_A, "Select all"},
    {Action::SelectAll, ImGuiMod_Ctrl | ImGuiKey_A, "Select all"},
    {Action::Deselect, ImGuiMod_Alt | ImGuiKey_A, "Deselect"},
    // Blender's transforms: the pointer, X/Y/Z and typed numbers; Enter or a click confirms.
    {Action::ModalGrab, ImGuiKey_G, "Grab"},
    {Action::ModalRotate, ImGuiKey_R, "Rotate"},
    {Action::ModalScale, ImGuiKey_S, "Scale"},
    {Action::DuplicateGrab, ImGuiMod_Shift | ImGuiKey_D, "Duplicate and grab"},
    {Action::SidePanel, ImGuiKey_N, "Inspector"},
    {Action::PreviousObject, ImGuiKey_LeftBracket, "Previous object"},
    {Action::NextObject, ImGuiKey_RightBracket, "Next object"},
    {Action::ToolSelect, ImGuiKey_Q, "Select tool"},
    {Action::ToolMove, ImGuiKey_W, "Move tool"},
    {Action::ToolRotate, ImGuiKey_E, "Rotate tool"},
    {Action::ToolScale, 0, "Scale tool"},
    {Action::LocalSpace, ImGuiKey_Comma, "Local or world axes"},
    {Action::SnapGrid, ImGuiMod_Shift | ImGuiKey_Tab, "Snap to grid"},
    {Action::ShowGrid, ImGuiMod_Shift | ImGuiKey_G, "Show grid"},
    {Action::FollowGround, ImGuiKey_B, "Follow ground"},
    {Action::Measure, ImGuiKey_M, "Measure"},
    {Action::Roads, ImGuiKey_T, "Road tools"},
    {Action::Place, ImGuiKey_P, "Place the browser's prototype"},
    {Action::DrawTrigger, ImGuiKey_F3, "Draw trigger"},
    {Action::DrawVirtualObject, ImGuiKey_F5, "Draw virtual object"},
    {Action::DrawLiquid, ImGuiKey_F4, "Draw liquid"},
    {Action::DrawSound, ImGuiMod_Shift | ImGuiKey_F5, "Draw ambient sound"},
    {Action::DrawDetail, ImGuiMod_Shift | ImGuiKey_F4, "Draw detail polygon"},
    {Action::DrawStopping, ImGuiMod_Shift | ImGuiKey_F8, "Draw stopping point"},
    {Action::DrawPath, ImGuiKey_F7, "Draw path"},
    {Action::DrawStreet, ImGuiMod_Shift | ImGuiKey_F7, "Draw street"},
    {Action::DrawSpawn, ImGuiKey_F9, "Place spawn point"},
    {Action::DrawWaiting, ImGuiMod_Shift | ImGuiKey_F3, "Place waiting point"},
    {Action::DrawFire, ImGuiKey_F6, "Place burning object"},
    {Action::DrawDecal, 0, "Place decal"},
    {Action::DrawBridge, 0, "Place bridge point"},
    {Action::MapProperties, ImGuiMod_Shift | ImGuiKey_F9, "Map properties"},
    {Action::DrawEntry, 0, "Place entry"},
    {Action::DrawExit, 0, "Place exit"},
    {Action::DrawCamera, 0, "Place camera"},
    {Action::DrawStartCamera, 0, "Place start camera"},
    {Action::DropToSurface, ImGuiMod_Shift | ImGuiKey_S, "Drop to surface"},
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
    {Action::FrameSelection, ImGuiKey_Period, "Frame selection"},
    {Action::FrameSelection, ImGuiKey_KeypadDecimal, "Frame selection"},
    {Action::FrameAll, ImGuiKey_Home, "Frame all"},
    {Action::Fly, ImGuiMod_Shift | ImGuiKey_GraveAccent, "Fly"},
    {Action::Fly, ImGuiMod_Shift | ImGuiKey_F, "Fly"},
    // Blender's numpad; the number row does the same with "Emulate numpad".
    {Action::ViewFront, ImGuiKey_Keypad1, "Front"},
    {Action::ViewBack, ImGuiMod_Ctrl | ImGuiKey_Keypad1, "Back"},
    {Action::ViewRight, ImGuiKey_Keypad3, "Right"},
    {Action::ViewLeft, ImGuiMod_Ctrl | ImGuiKey_Keypad3, "Left"},
    {Action::ViewTop, ImGuiKey_Keypad7, "Top"},
    {Action::ViewBottom, ImGuiMod_Ctrl | ImGuiKey_Keypad7, "Bottom"},
    {Action::ViewOpposite, ImGuiKey_Keypad9, "Opposite view"},
    {Action::ViewOrtho, ImGuiKey_Keypad5, "Orthographic"},
    {Action::OrbitLeft, ImGuiKey_Keypad4, "Orbit left"},
    {Action::OrbitRight, ImGuiKey_Keypad6, "Orbit right"},
    {Action::OrbitUp, ImGuiKey_Keypad8, "Orbit up"},
    {Action::OrbitDown, ImGuiKey_Keypad2, "Orbit down"},
    {Action::ZoomIn, ImGuiKey_KeypadAdd, "Zoom in"},
    {Action::ZoomOut, ImGuiKey_KeypadSubtract, "Zoom out"},
    {Action::Mirror, ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_D, "Mirror"},
    {Action::Deselect, ImGuiKey_Escape, "Deselect"},
    // Blender's edit mode, for the polygons of a light. There E extrudes, L takes the whole polygon.
    {Action::EditShapes, ImGuiKey_Tab, "Edit shapes"},
    {Action::Extrude, 0, "Extrude"},
    {Action::Subdivide, 0, "Subdivide"},
    {Action::Flatten, 0, "Flatten"},
    {Action::NewPrototype, ImGuiMod_Ctrl | ImGuiKey_N, "New prototype..."},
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

// The number row's chord for a numpad one, for keyboards without a numpad; 0 for the rest.
inline ImGuiKeyChord emulated_numpad(ImGuiKeyChord chord) {
    const auto key = static_cast<ImGuiKey>(chord & ~ImGuiMod_Mask_);
    ImGuiKey row = ImGuiKey_None;
    if (key >= ImGuiKey_Keypad0 && key <= ImGuiKey_Keypad9) {
        row = static_cast<ImGuiKey>(ImGuiKey_0 + (key - ImGuiKey_Keypad0));
    } else if (key == ImGuiKey_KeypadDecimal) {
        row = ImGuiKey_Period;
    } else if (key == ImGuiKey_KeypadAdd) {
        row = ImGuiKey_Equal;
    } else if (key == ImGuiKey_KeypadSubtract) {
        row = ImGuiKey_Minus;
    }
    return row == ImGuiKey_None ? 0 : (chord & ImGuiMod_Mask_) | row;
}

// The names of a Mac keyboard in a text written with the others': tooltips and hints.
inline std::string platform_keys(std::string text) {
    if (!ImGui::GetIO().ConfigMacOSXBehaviors) {
        return text;
    }
    // In this order: "Delete or Backspace" is one key there, the one labelled Delete.
    static constexpr std::pair<std::string_view, std::string_view> kNames[] = {
        {"Delete or Backspace", "Delete"},
        {"Backspace", "Delete"},
        {"Ctrl", "Cmd"},
        {"Alt", "Option"},
        {"Enter", "Return"}};
    for (const auto& [from, to] : kNames) {
        for (std::size_t at = text.find(from); at != std::string::npos;
             at = text.find(from, at + to.size())) {
            text.replace(at, from.size(), to);
        }
    }
    return text;
}

// "Cmd+Shift+R": what a menu shows beside the action.
inline std::string key_text(ImGuiKeyChord chord) {
    if (chord == 0) {
        return {};
    }
    const bool mac = ImGui::GetIO().ConfigMacOSXBehaviors;
    std::string out;
    if (chord & ImGuiMod_Ctrl) {
        out += mac ? "Cmd+" : "Ctrl+";
    }
    if (chord & ImGuiMod_Shift) {
        out += "Shift+";
    }
    if (chord & ImGuiMod_Alt) {
        out += mac ? "Option+" : "Alt+";
    }
    const auto key = static_cast<ImGuiKey>(chord & ~ImGuiMod_Mask_);
    if (mac && key == ImGuiKey_Delete) {
        return out + "Fn+Delete";
    }
    return out + platform_keys(ImGui::GetKeyName(key));
}

} // namespace oe::editor_app
