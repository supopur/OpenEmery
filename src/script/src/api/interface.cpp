// Legacy interface requests use the calling player, defaulting to the host.
#include "oe/script/legacy_interface.hpp"

#include "api/bridge.hpp"
#include "api/texts.hpp"
#include "host_hooks.hpp"
#include "oe/vfs/path.hpp"
#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace oe::script {

static sim::PlayerInterface* current_interface() {
    auto* state = detail::presentation();
    if (!state) return nullptr;
    auto* s = detail::bridge_simulation();
    const auto player = s ? s->script_player() : sim::kNoPlayer;
    return &state->player(player == sim::kNoPlayer ? sim::kHostPlayer : player);
}

static bool same_id(const std::string& a, const char* b) {
    if (b == nullptr || a.size() != std::char_traits<char>::length(b)) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
        if (fold(a[i]) != fold(b[i])) return false;
    }
    return true;
}

NavigatorState navigator_state() {
    const auto* ui = current_interface();
    return ui ? ui->navigator : NavigatorState{};
}

void change_navigator(const std::function<void(NavigatorState&)>& change) {
    if (auto* ui = current_interface()) change(ui->navigator);
}

void report_mouse(float x, float y) {
    if (auto* ui = current_interface()) ui->report_mouse(x, y);
}

void report_vehicle_order(const std::string& unit, bool targeted) {
    if (auto* ui = current_interface()) ui->report_order(unit, targeted);
}

void reset_navigator() {
    if (auto* ui = current_interface()) *ui = {};
}

} // namespace oe::script

namespace oe::legacy_api {

using script::change_navigator;
using script::NavigatorState;

namespace {

// Match the mounted asset cache, where an unprefixed texture and mod: name the same asset.
std::string texture_key(const char* name) {
    auto parsed = vfs::parse(name ? name : "");
    if (parsed.path.empty()) return {};
    return (parsed.device == "base" ? "base:" : "") + vfs::fold_case(parsed.path);
}

auto screen_slot(sim::NavigatorState& state, const std::string& key) {
    return std::ranges::find_if(state.screens, [&](const auto& clip) {
        return clip && clip->texture == key;
    });
}

} // namespace

bool Audio::PlayTextureVideo(const char* texture, const char* video, bool loop) {
    const auto key = texture_key(texture);
    if (key.empty() || !video || !*video) return false;
    auto* ui = script::current_interface();
    if (!ui) return false;
    auto& screens = ui->navigator.screens;
    auto slot = screen_slot(ui->navigator, key);
    if (slot == screens.end()) slot = std::ranges::find_if(screens, [](const auto& clip) { return !clip; });
    if (slot == screens.end()) return false;
    auto& id = ui->next_screen_request;
    do {
        ++id;
    } while (!id || std::ranges::any_of(screens, [id](const auto& clip) { return clip && clip->request == id; }));
    *slot = sim::ScreenClip{key, video, loop, id};
    return true;
}

bool Audio::IsTextureVideoPlaying(const char* texture) {
    auto* ui = script::current_interface();
    if (!ui) return false;
    auto& state = ui->navigator;
    return screen_slot(state, texture_key(texture)) != state.screens.end();
}

bool Audio::StopTextureVideo(const char* texture) {
    auto* ui = script::current_interface();
    if (!ui) return false;
    auto& state = ui->navigator;
    const auto slot = screen_slot(state, texture_key(texture));
    if (slot == state.screens.end()) return false;
    slot->reset();
    return true;
}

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
bool ScriptInterface::IsNavigatorWindowOpen() {
    const auto state = script::navigator_state();
    return !state.hidden && state.window_open;
}
bool ScriptInterface::IsFireDepartmentWindowOpen() { return script::navigator_state().fire_window_open; }
bool ScriptInterface::IsFireDepartmentVehicleSelected(const char* unit) {
    return script::same_id(script::navigator_state().selected_vehicle, unit);
}


void ScriptInterface::HideInterface() { change_navigator([](auto& s) { s.interface_hidden = true; }); }
void ScriptInterface::ResumeFromHideInterface() { change_navigator([](auto& s) { s.interface_hidden = false; }); }
void ScriptInterface::HideMouseCursor(bool hidden) {
    change_navigator([hidden](auto& s) { s.cursor_hidden = hidden; });
}
void ScriptInterface::BlinkAmbulanceVehicle(const char* unit, bool on) {
    BlinkFireDepartmentVehicle(unit, on);
}
bool ScriptInterface::IsAmbulanceWindowOpen() { return script::navigator_state().ambulance_window_open; }
bool ScriptInterface::IsAmbulanceVehicleSelected(const char* unit) {
    const auto state = script::navigator_state();
    return state.ambulance_window_open && script::same_id(state.selected_vehicle, unit);
}

void ScriptInterface::ShowNotice(const char* key) {
    const auto text = key ? texts::resolve(key) : std::string{};
    change_navigator([&](auto& s) {
        if (++s.notice_id == 0) ++s.notice_id;
        s.notice = text;
        s.notice_ok = false;
    });
}
void ScriptInterface::HideNotice() {
    if (auto* ui = script::current_interface()) {
        ui->briefing_notice = 0;
        ui->navigator.notice.clear();
    }
}
bool ScriptInterface::NoticeIsHidden() { return script::navigator_state().notice.empty(); }
bool ScriptInterface::DidUserHitOK() { return script::navigator_state().notice_ok; }

int ScriptInterface::ShowTutorialInstruction(const char* key, int, float, float) {
    const auto text = key ? texts::resolve(key) : std::string{};
    int id = 0;
    change_navigator([&](auto& s) {
        s.instruction = text;
        if (s.instruction_id == std::numeric_limits<int>::max()) s.instruction_id = 0;
        id = ++s.instruction_id;
    });
    return id;
}
void ScriptInterface::CloseTutorialInstruction(int id) {
    change_navigator([id](auto& s) {
        if (id < 0 || id == s.instruction_id) s.instruction.clear();
    });
}

void ScriptInterface::OpenRadar() {
    change_navigator([&](NavigatorState& s) { ++s.open_radar; });
}

void ScriptInterface::OpenInfoBar() {
    change_navigator([&](NavigatorState& s) { ++s.open_info; });
}

void ScriptInterface::CloseAllVehicleBrowsers() {
    change_navigator([&](NavigatorState& s) { ++s.close_browsers; });
}

void ScriptInterface::ShowActionBar() {
    change_navigator([&](NavigatorState& s) { s.action_hidden = false; });
}

void ScriptInterface::HideActionBar() {
    change_navigator([&](NavigatorState& s) { s.action_hidden = true; });
}

void ScriptInterface::OpenActionBar() {
    change_navigator([&](NavigatorState& s) { s.action_hidden = false; ++s.open_requests; });
}

void ScriptInterface::LockObjectivesWindow() {
    change_navigator([&](NavigatorState& s) { s.objectives_locked = true; });
}

void ScriptInterface::UnlockObjectivesWindow() {
    change_navigator([&](NavigatorState& s) { s.objectives_locked = false; });
}

void ScriptInterface::EnableOpenCloseBaseWindow() {
    change_navigator([&](NavigatorState& s) { s.objectives_locked = false; s.keep_open = false; });
}

void ScriptInterface::OpenObjectives() {
    change_navigator([&](NavigatorState& s) { s.show_objectives = true; ++s.objectives_request; });
}

void ScriptInterface::CloseObjectives() {
    change_navigator([&](NavigatorState& s) { s.show_objectives = false; ++s.objectives_request; });
}

void ScriptInterface::ShowObjectives() {
    change_navigator([&](NavigatorState& s) { s.show_objectives = true; ++s.objectives_request; });
}

void ScriptInterface::HideObjectives() {
    change_navigator([&](NavigatorState& s) { s.show_objectives = false; ++s.objectives_request; });
}

void ScriptInterface::BlinkObjectivesOpenCloseButton(bool on) {
    change_navigator([&](NavigatorState& s) { s.objectives_blink = on; });
}

void ScriptInterface::BlinkSendVehicleButton(bool on) {
    change_navigator([&](NavigatorState& s) { s.send_blink = on; });
}

void ScriptInterface::BlinkSendVehicleTargetButton(bool on) {
    change_navigator([&](NavigatorState& s) { s.target_blink = on; });
}

void ScriptInterface::SetEnableActionButtonsBlinking(bool on) {
    change_navigator([&](NavigatorState& s) { s.blink_enabled = on; });
}

void ScriptInterface::SetBaseWindowKeepOpen(bool on) {
    change_navigator([&](NavigatorState& s) { s.keep_open = on; });
}

bool ScriptInterface::IsObjectivesWindowOpen() {
    return script::navigator_state().objectives_open;
}

bool ScriptInterface::IsEquipmentMenuOpen() {
    return script::navigator_state().equipment_open;
}

bool ScriptInterface::GetOrderTargetMode() {
    return script::navigator_state().targeting;
}

bool ScriptInterface::IsTargetOkButtonBlinking() {
    return script::navigator_state().target_blink;
}

int ScriptInterface::GetNumVehicleCrewMembersAdded() {
    return script::navigator_state().crew_count;
}

void ScriptInterface::BlinkActionButton(int index) {
    change_navigator([&](NavigatorState& s) { s.action_index = index; s.action_name.clear(); });
}

void ScriptInterface::BlinkActionButton(const char* name) {
    change_navigator([&](NavigatorState& s) { s.action_index = -1; s.action_name = name ? name : ""; });
}

void ScriptInterface::BlinkEquipmentButton(int index) {
    change_navigator([&](NavigatorState& s) { s.equipment_index = index; s.equipment_name.clear(); });
}

void ScriptInterface::BlinkEquipmentButton(const char* name) {
    change_navigator([&](NavigatorState& s) { s.equipment_index = -1; s.equipment_name = name ? name : ""; });
}

void ScriptInterface::BlinkCrewButton(const char* name, bool on) {
    change_navigator([&](NavigatorState& s) { s.crew_name = on && name ? name : ""; });
}

void ScriptInterface::SetMission(const char* key) {
    auto text = key ? texts::resolve(key) : std::string{};
    // Briefing strings in the language table use literal backslash-n breaks.
    for (std::size_t pos = 0; (pos = text.find(R"(\n)", pos)) != std::string::npos; ++pos)
        text.replace(pos, 2, 1, '\n');
    if (auto* ui = script::current_interface()) {
        auto& nav = ui->navigator;
        nav.mission_text = text;
        // A script may open the briefing before giving it a text.
        if (ui->briefing_notice && ui->briefing_notice == nav.notice_id)
            nav.notice = text;
    }
}

void ScriptInterface::ShowBriefing() {
    ShowNotice(script::navigator_state().mission_text.c_str());
    if (auto* ui = script::current_interface()) {
        // A new briefing brings the interface back after the outgoing scene's fade.
        ui->navigator.interface_hidden = false;
        ui->briefing_notice = ui->navigator.notice_id;
    }
}

void ScriptInterface::HideBriefing() {
    HideNotice();
}


void ScriptInterface::ShowTutorialMessage(const char* key, const char* audio, float duration) {
    auto* s = bridge::simulation();
    if (!s || !key) return;
    if (audio && *audio) Audio::PlaySample(audio);
    const float seconds = std::isfinite(duration) && duration > 0 ? duration : 5.0f;
    auto& ui = *script::current_interface();
    ui.tutorial_message = texts::resolve(key);
    ui.tutorial_end = s->time() + seconds;
}

bool ScriptInterface::IsTutorialMessageOpen() {
    const auto* s = bridge::simulation();
    return s && s->time() < script::current_interface()->tutorial_end;
}

void ScriptInterface::SetRadarTexture(const char* path) {
    auto parsed = vfs::parse(path ? path : "");
    std::string image;
    if (!parsed.path.empty()) {
        const auto start = parsed.path.find_last_of('/') + 1;
        if (parsed.path.find('.', start) == std::string::npos) parsed.path += ".dds";
        image = parsed.device.empty() ? parsed.path : parsed.device + ":" + parsed.path;
    }
    change_navigator([&](auto& s) { s.radar_texture = image; });
}

void ScriptInterface::SetMessageTickerSpeed(float speed) {
    if (std::isfinite(speed) && speed >= 0 && speed <= 10000)
        change_navigator([&](auto& s) { s.ticker_speed = speed; });
}
bool ScriptInterface::IsMessageTickerOpen() { return script::navigator_state().ticker_open; }

void ScriptInterface::ShowMap() { ShowRadar(); }
void ScriptInterface::HideMap() { HideRadar(); }
void ScriptInterface::DisableMap(bool disabled) { DisableRadar(disabled); }
void ScriptInterface::DisableRadar(bool disabled) {
    change_navigator([&](auto& s) { s.radar_disabled = disabled; });
}
void ScriptInterface::DisableInfoBar(bool disabled) {
    change_navigator([&](auto& s) { s.info_disabled = disabled; });
}
void ScriptInterface::DisableVehicleBrowser(bool disabled) {
    change_navigator([&](auto& s) { s.browser_disabled = disabled; });
}
void ScriptInterface::ShowVehicleBrowser() { change_navigator([](auto& s) { s.browser_hidden = false; }); }
void ScriptInterface::HideVehicleBrowser() { change_navigator([](auto& s) { s.browser_hidden = true; }); }
void ScriptInterface::SetShowVehiclePageAfterOrder(bool on) {
    change_navigator([&](auto& s) { s.show_after_order = on; });
}
void ScriptInterface::SetVehicleBrowserAutohide(bool on) {
    change_navigator([&](auto& s) { s.browser_autohide = on; });
}
void ScriptInterface::EnableTutorialMode() { change_navigator([](auto& s) { s.tutorial = true; }); }
void ScriptInterface::DisableTutorialMode() {
    change_navigator([](auto& s) {
        s.tutorial = false;
        s.instruction.clear();
        s.crew_name.clear();
        s.action_name.clear();
        s.equipment_name.clear();
        s.action_index = s.equipment_index = -1;
        s.target_blink = s.send_blink = false;
    });
}


bool Input::LeftButtonPressed() {
    const auto* ui = script::current_interface();
    return ui && ui->mouse_buttons.left;
}
bool Input::RightButtonPressed() {
    const auto* ui = script::current_interface();
    return ui && ui->mouse_buttons.right;
}
bool Input::MiddleButtonPressed() {
    const auto* ui = script::current_interface();
    return ui && ui->mouse_buttons.middle;
}

void ScriptInterface::GetMousePos(float& x, float& y) {
    auto& ui = *script::current_interface();
    ui.navigator.mouse_requested = true;
    x = ui.mouse_x;
    y = ui.mouse_y;
}
bool ScriptInterface::IsVehicleOrdered(const char* unit) {
    const auto& ordered = script::current_interface()->ordered;
    return !ordered.empty() && script::same_id(ordered, unit);
}
bool ScriptInterface::IsVehicleOrderedWithTarget(const char* unit) {
    const auto& targeted = script::current_interface()->targeted_order;
    return !targeted.empty() && script::same_id(targeted, unit);
}

void ScriptInterface::ShowTips() { change_navigator([](auto& s) { s.show_tips = true; }); }
void ScriptInterface::OpenTips() { ShowTips(); }
void ScriptInterface::HideTips() { change_navigator([](auto& s) { s.show_tips = false; }); }
void ScriptInterface::ShowVisibleTutorialOverlay() { change_navigator([](auto& s) { s.overlay = 1; }); }
void ScriptInterface::ShowInvisibleTutorialOverlay() { change_navigator([](auto& s) { s.overlay = 2; }); }
void ScriptInterface::HideTutorialOverlay() { change_navigator([](auto& s) { s.overlay = 0; }); }
void ScriptInterface::ShowMainMenu() { change_navigator([](auto& s) { ++s.menu_requests; }); }
void ScriptInterface::UnlockExit() { change_navigator([](auto& s) { s.exit_unlocked = true; }); }
void ScriptInterface::UnlockActionButton(int index) {
    if (index < 0) return;
    const auto bit = sim::action_button_bit(static_cast<std::size_t>(index));
    if (bit) change_navigator([bit](auto& s) { s.unlocked_buttons |= bit; });
}
void ScriptInterface::BlinkPopupMenuCommand(const char* name, bool on) {
    change_navigator([&](auto& s) { s.popup_command = name && on ? name : ""; });
}

} // namespace oe::legacy_api
