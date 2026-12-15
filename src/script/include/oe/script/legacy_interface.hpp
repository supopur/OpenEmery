#pragma once
// The parts of the in-game interface that scripts drive and read (ScriptInterface::
// …Navigator…, BlinkFireDepartmentVehicle, IsFireDepartmentVehicleSelected): mods
// and tutorials hide, open, disable or highlight the navigator and its vehicle list
// (docs/legacy/behaviour.md, "In-game interface"). Scripts run on the simulation
// thread and the interface on the main thread, so the state is shared under a lock:
// read it with navigator_state(), change it with change_navigator().

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace oe::script {

struct NavigatorState {
    // Set by scripts.
    bool hidden = false;          // HideNavigator / ShowNavigator
    bool disabled = false;        // DisableNavigator(true): it takes no clicks
    std::uint64_t open_requests = 0; // counts OpenNavigator calls: the interface opens it when this grows
    bool fire_enabled = true;      // EnableNavigatorFireDepartmentButton
    bool ambulance_enabled = true; // EnableNavigatorAmbulanceButton
    bool fire_blink = false;       // BlinkNavigatorFireDepartmentButton
    bool ambulance_blink = false;  // BlinkNavigatorAmbulanceButton
    bool objectives_blink = false; // BlinkNavigatorObjectivesButton
    bool open_close_blink = false; // BlinkNavigatorOpenCloseButton
    std::vector<std::string> blinking_vehicles; // BlinkFireDepartmentVehicle: unit ids ("RW")
    // Set by the interface.
    bool window_open = false;      // IsNavigatorWindowOpen: the navigator is not collapsed
    bool fire_window_open = false; // IsFireDepartmentWindowOpen: the fire tab's vehicle list shows
    std::string selected_vehicle;  // IsFireDepartmentVehicleSelected: the unit id last picked in the list
};

NavigatorState navigator_state();
void change_navigator(const std::function<void(NavigatorState&)>& change);
// Back to the start (a new game).
void reset_navigator();

} // namespace oe::script
