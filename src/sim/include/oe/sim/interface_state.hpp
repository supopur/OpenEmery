#pragma once
// What scripts tell the players' interface, as plain data: the navigator and its vehicle
// list, and the buttons of the command bar. The simulation's side fills these in (the
// script host); views get them through the protocol (docs/multiplayer.md).

#include <array>
#include <optional>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace oe::sim {

// All command indices beyond the mask remain under the command script's control.
constexpr std::uint32_t action_button_bit(std::size_t index) {
    return index < 32 ? std::uint32_t{1} << index : 0;
}

// Bound both wire allocation and the number of simultaneous decoder workers.
inline constexpr std::size_t kMaxScreenVideos = 8;
struct ScreenClip {
    std::string texture, path;
    bool loop = false;
    std::uint32_t request = 0;
    bool operator==(const ScreenClip&) const = default;
};

// Held buttons, independent of the selected unit, cursor position or command bar.
struct MouseButtons {
    bool left = false, right = false, middle = false;
    bool operator==(const MouseButtons&) const = default;
};

// The parts of the in-game interface that scripts drive and read (ScriptInterface::
// …Navigator…, BlinkFireDepartmentVehicle, IsFireDepartmentVehicleSelected): mods
// and tutorials hide, open, disable or highlight the navigator and its vehicle list
// (docs/legacy/behaviour.md, "In-game interface").
struct NavigatorState {
    // Set by scripts.
    bool hidden = false;             // HideNavigator / ShowNavigator
    bool radar_hidden = false;       // HideRadar / ShowRadar: the minimap
    bool infobar_hidden = false;     // HideInfoBar / ShowInfoBar: the selected unit's panel
    bool disabled = false;           // DisableNavigator(true): it takes no clicks
    std::uint64_t open_requests = 0; // counts OpenNavigator calls: the interface opens it when this grows
    bool fire_enabled = true;        // EnableNavigatorFireDepartmentButton
    bool ambulance_enabled = true;   // EnableNavigatorAmbulanceButton
    bool fire_blink = false;         // BlinkNavigatorFireDepartmentButton
    bool ambulance_blink = false;    // BlinkNavigatorAmbulanceButton
    bool objectives_blink = false;   // BlinkNavigatorObjectivesButton
    bool open_close_blink = false;   // BlinkNavigatorOpenCloseButton
    std::vector<std::string> blinking_vehicles; // BlinkFireDepartmentVehicle: unit ids ("RW")
    bool browser_hidden = false, browser_disabled = false, radar_disabled = false, info_disabled = false;
    bool show_after_order = true, browser_autohide = true;
    bool tutorial = false, ticker_open = false;
    float ticker_speed = 75;
    std::array<std::optional<ScreenClip>, kMaxScreenVideos> screens;

    void finish_screen(std::uint32_t request) {
        if (!request) return;
        for (auto& clip : screens) {
            if (clip && clip->request == request) clip.reset();
        }
    }
    std::string radar_texture;
    bool show_tips = false, exit_unlocked = false, mouse_requested = false;
    std::uint8_t overlay = 0; // 1 visible, 2 transparent, both capture input
    std::uint32_t menu_requests = 0, unlocked_buttons = 0;
    std::string popup_command;
    bool action_hidden = false, objectives_locked = false, keep_open = false;
    bool send_blink = false, target_blink = false, blink_enabled = true;
    std::string action_name, equipment_name, crew_name, mission_text;
    int action_index = -1, equipment_index = -1;
    std::uint32_t objectives_request = 0, close_browsers = 0, open_info = 0, open_radar = 0;
    bool show_objectives = false;
    bool objectives_open = false, equipment_open = false, targeting = false;
    int crew_count = 0;
    bool interface_hidden = false, cursor_hidden = false;
    bool ambulance_window_open = false;
    std::string notice, instruction;
    std::uint32_t notice_id = 0;
    bool notice_ok = false;
    int instruction_id = 0;
    // Set by the interface.
    bool window_open = true;       // The HUD starts expanded, before its first client report.
    bool fire_window_open = false; // IsFireDepartmentWindowOpen: the fire tab's vehicle list shows
    std::string selected_vehicle;  // IsFireDepartmentVehicleSelected: the unit id last picked in the list

    bool operator==(const NavigatorState&) const = default;
};

// One button of the command bar.
struct CommandButton {
    std::string name;          // the command, as its script spells it
    std::string icon;          // SetIcon, else the name in lower case (UI/Game/Icons/Commands/<icon>_*.dds)
    std::string label;         // SetCommandName, else the name: the text id of the label (Lang/*/command.xml)
    bool enabled = true;       // false: the object has it, disabled (EnableCommand(…, false))
    // false: its CheckPossible failed. The button keeps its place and shows its disabled picture,
    // and a press still offers it the units (likely: BFERF's greyed patrol buttons work).
    bool possible = true;
    // RESTRICT_SELFEXECUTE: pressing the button runs it on the units at once and never picks it.
    // Any other button is picked and also offered the units themselves: it runs at once when its
    // CheckTarget takes them (script::press_command).
    bool self_execute = false;
    bool equipment = false;  // CGROUP_GETEQUIPMENT: shown behind the Equip button (docs/legacy/behaviour.md)
    bool left_click = false; // SetActivationByLeftClick: once picked, a left click runs it (likely)

    bool operator==(const CommandButton&) const = default;
};

} // namespace oe::sim
