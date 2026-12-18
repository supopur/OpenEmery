#pragma once
// What scripts tell the players' interface, as plain data: the navigator and its vehicle
// list, and the buttons of the command bar. The simulation's side fills these in (the
// script host); views get them through the protocol (docs/multiplayer.md).

#include <cstdint>
#include <string>
#include <vector>

namespace oe::sim {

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
    // Set by the interface.
    bool window_open = false;      // IsNavigatorWindowOpen: the navigator is not collapsed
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
