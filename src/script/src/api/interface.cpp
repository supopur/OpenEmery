// The navigator as scripts see it (oe/script/legacy_interface.hpp): the state the
// interface shows and reports back, behind a lock.
#include "oe/script/legacy_interface.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <mutex>

namespace oe::script {

namespace {

std::mutex g_mutex;
NavigatorState g_state;

} // namespace

static bool same_id(const std::string& a, const char* b) {
    if (b == nullptr || a.size() != std::char_traits<char>::length(b)) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
        if (fold(a[i]) != fold(b[i])) return false;
    }
    return true;
}

NavigatorState navigator_state() {
    std::lock_guard lock(g_mutex);
    return g_state;
}

void change_navigator(const std::function<void(NavigatorState&)>& change) {
    std::lock_guard lock(g_mutex);
    change(g_state);
}

void reset_navigator() {
    std::lock_guard lock(g_mutex);
    g_state = {};
}

} // namespace oe::script

namespace oe::legacy_api {

using script::change_navigator;
using script::NavigatorState;

void ScriptInterface::HideNavigator() { change_navigator([](NavigatorState& s) { s.hidden = true; }); }
void ScriptInterface::ShowNavigator() { change_navigator([](NavigatorState& s) { s.hidden = false; }); }
void ScriptInterface::HideRadar() { change_navigator([](NavigatorState& s) { s.radar_hidden = true; }); }
void ScriptInterface::ShowRadar() { change_navigator([](NavigatorState& s) { s.radar_hidden = false; }); }
void ScriptInterface::HideInfoBar() { change_navigator([](NavigatorState& s) { s.infobar_hidden = true; }); }
void ScriptInterface::ShowInfoBar() { change_navigator([](NavigatorState& s) { s.infobar_hidden = false; }); }
void ScriptInterface::OpenNavigator() { change_navigator([](NavigatorState& s) { ++s.open_requests; }); }
void ScriptInterface::DisableNavigator(bool disable) {
    change_navigator([disable](NavigatorState& s) { s.disabled = disable; });
}
void ScriptInterface::EnableNavigatorFireDepartmentButton(bool on) {
    change_navigator([on](NavigatorState& s) { s.fire_enabled = on; });
}
void ScriptInterface::EnableNavigatorAmbulanceButton(bool on) {
    change_navigator([on](NavigatorState& s) { s.ambulance_enabled = on; });
}
void ScriptInterface::BlinkNavigatorFireDepartmentButton(bool on) {
    change_navigator([on](NavigatorState& s) { s.fire_blink = on; });
}
void ScriptInterface::BlinkNavigatorAmbulanceButton(bool on) {
    change_navigator([on](NavigatorState& s) { s.ambulance_blink = on; });
}
void ScriptInterface::BlinkNavigatorObjectivesButton(bool on) {
    change_navigator([on](NavigatorState& s) { s.objectives_blink = on; });
}
void ScriptInterface::BlinkNavigatorOpenCloseButton(bool on) {
    change_navigator([on](NavigatorState& s) { s.open_close_blink = on; });
}
void ScriptInterface::BlinkFireDepartmentVehicle(const char* unit, bool on) {
    if (unit == nullptr || *unit == 0) return;
    change_navigator([&](NavigatorState& s) {
        auto& v = s.blinking_vehicles;
        const auto it = std::find_if(v.begin(), v.end(), [&](const std::string& id) { return script::same_id(id, unit); });
        if (on && it == v.end()) v.emplace_back(unit);
        if (!on && it != v.end()) v.erase(it);
    });
}
bool ScriptInterface::IsNavigatorWindowOpen() { return script::navigator_state().window_open; }
bool ScriptInterface::IsFireDepartmentWindowOpen() { return script::navigator_state().fire_window_open; }
bool ScriptInterface::IsFireDepartmentVehicleSelected(const char* unit) {
    return script::same_id(script::navigator_state().selected_vehicle, unit);
}

} // namespace oe::legacy_api
