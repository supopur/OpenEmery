#include "settings_dialog.hpp"

#include "asset_browser.hpp"
#include "map_tools.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/editor/preferences.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace oe::editor_app {
namespace {

constexpr float kMinUiScale = 0.5f;
constexpr float kMaxUiScale = 3.0f;
constexpr float kUiScaleStep = 0.1f;

float round_scale(float scale) {
    return std::clamp(std::round(scale * 100.0f) / 100.0f, kMinUiScale, kMaxUiScale);
}

void draw_interface_tab(editor::Preferences& preferences, AssetBrowser& browser, float& pending_ui_scale) {
    float pct = pending_ui_scale * 100.0f;
    ImGui::SetNextItemWidth(12 * ImGui::GetFontSize());
    if (ImGui::SliderFloat("UI scale", &pct, kMinUiScale * 100.0f, kMaxUiScale * 100.0f, "%.0f%%")) {
        pending_ui_scale = round_scale(pct / 100.0f);
    }
    ui_mark("settings.ui_scale");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        preferences.ui_scale = pending_ui_scale;
    }
    ImGui::SameLine();
    if (ImGui::Button("-##ui_scale")) {
        pending_ui_scale = round_scale(preferences.ui_scale - kUiScaleStep);
        preferences.ui_scale = pending_ui_scale;
    }
    tip("Smaller UI");
    ImGui::SameLine();
    if (ImGui::Button("+##ui_scale")) {
        pending_ui_scale = round_scale(preferences.ui_scale + kUiScaleStep);
        preferences.ui_scale = pending_ui_scale;
    }
    tip("Larger UI");
    ImGui::SameLine();
    if (ImGui::Button("100%##ui_scale")) {
        pending_ui_scale = 1.0f;
        preferences.ui_scale = 1.0f;
    }
    ui_mark("settings.ui_scale_reset");
    help("Scales text, icons and spacing on top of the display scale.");

    float icon = browser.icon_size();
    ImGui::SetNextItemWidth(12 * ImGui::GetFontSize());
    if (ImGui::SliderFloat("Asset icons", &icon, 3.0f, 16.0f, "%.1f")) {
        browser.set_icon_size(icon);
        preferences.asset_icon = browser.icon_size();
    }
    ui_mark("settings.asset_icon");
    help("Size of asset browser thumbnails, in text heights.");
}

void draw_camera_tab(editor::Preferences& preferences) {
    ImGui::Checkbox("Trackball orbit", &preferences.orbit_trackball);
    help("Orbit freely instead of keeping Z up.");
    ImGui::Checkbox("Zoom to mouse", &preferences.zoom_to_pointer);
    help("Zoom towards what is under the pointer instead of the middle.");
    ImGui::Checkbox("Orbit selection", &preferences.orbit_selection);
    help("Orbit around the selected objects' middle.");
    ImGui::Checkbox("Auto depth", &preferences.auto_depth);
    help("Orbit, pan and zoom about the surface under the pointer.");
    ImGui::Checkbox("Smooth views", &preferences.smooth_views);
    help("Axis views and framing glide smoothly.");
    ImGui::Checkbox("Emulate numpad", &preferences.emulate_numpad);
    help("Use the number row for numpad views.");

    static constexpr const char* kNavigationNames[] = {"Automatic", "Touchpad", "Mouse"};
    int nav = static_cast<int>(preferences.navigation);
    ImGui::SetNextItemWidth(12 * ImGui::GetFontSize());
    if (ImGui::Combo("Scrolling", &nav, kNavigationNames, static_cast<int>(std::size(kNavigationNames)))) {
        preferences.navigation = static_cast<editor::Navigation>(nav);
    }
    help("Tell touchpad gestures apart from a mouse wheel.");
}

void draw_tools_tab(ToolSettings& tools) {
    ImGui::SetNextItemWidth(10 * ImGui::GetFontSize());
    ImGui::DragFloat("Grid step (m)", &tools.grid_m, 0.1f, 0.1f, 10.0f, "%.2g");
    tools.grid_m = std::clamp(tools.grid_m, 0.1f, 10.0f);
    ImGui::SetNextItemWidth(10 * ImGui::GetFontSize());
    ImGui::DragFloat("Angle step (deg)", &tools.angle_degrees, 1.0f, 1.0f, 90.0f, "%.0f");
    tools.angle_degrees = std::clamp(tools.angle_degrees, 1.0f, 90.0f);
    ImGui::Checkbox("Snap to grid", &tools.snap);
    ImGui::Checkbox("Follow ground", &tools.follow);
    ImGui::Checkbox("Show grid", &tools.grid);
}

void reset_to_defaults(editor::Preferences& preferences, ToolSettings& tools, AssetBrowser& browser,
                       float& pending_ui_scale) {
    const editor::Preferences defaults;
    preferences.ui_scale = defaults.ui_scale;
    pending_ui_scale = defaults.ui_scale;
    preferences.asset_icon = defaults.asset_icon;
    browser.set_icon_size(defaults.asset_icon);

    preferences.orbit_trackball = defaults.orbit_trackball;
    preferences.zoom_to_pointer = defaults.zoom_to_pointer;
    preferences.orbit_selection = defaults.orbit_selection;
    preferences.auto_depth = defaults.auto_depth;
    preferences.smooth_views = defaults.smooth_views;
    preferences.emulate_numpad = defaults.emulate_numpad;
    preferences.navigation = defaults.navigation;

    tools.grid_m = defaults.grid_m;
    tools.angle_degrees = defaults.angle_degrees;
    tools.snap = defaults.tool_snap;
    tools.follow = defaults.tool_follow;
    tools.grid = defaults.tool_grid;
}

} // namespace

void SettingsDialog::open(float ui_scale) {
    open_ = true;
    open_popup_ = true;
    pending_ui_scale_ = round_scale(ui_scale);
}

void SettingsDialog::draw(editor::Preferences& preferences, ToolSettings& tools, AssetBrowser& browser) {
    if (open_popup_) {
        ImGui::OpenPopup("Settings");
        open_popup_ = false;
    }
    if (!open_) {
        return;
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(32 * em, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Settings", &open_,
                                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        return;
    }
    if (ImGui::BeginTabBar("settings_tabs")) {
        if (ImGui::BeginTabItem("Interface")) {
            draw_interface_tab(preferences, browser, pending_ui_scale_);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Camera & Input")) {
            draw_camera_tab(preferences);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Tools & Grid")) {
            draw_tools_tab(tools);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::Separator();
    if (ImGui::Button("Reset defaults")) {
        reset_to_defaults(preferences, tools, browser, pending_ui_scale_);
    }
    ui_mark("settings.reset");
    ImGui::SameLine();
    const float close_w = button_width("Close");
    if (const float spare = ImGui::GetContentRegionAvail().x - close_w; spare > 0) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + spare);
    }
    if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        open_ = false;
        ImGui::CloseCurrentPopup();
    }
    ui_mark("settings.close");
    ImGui::EndPopup();
}

} // namespace oe::editor_app
