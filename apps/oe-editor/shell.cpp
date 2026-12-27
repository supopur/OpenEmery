// The editor's frame around the viewport: a layout of its own for each thing being edited, the tabs
// that switch between them, the one Properties panel, and what is opened again at the next start.

#include "editor_app.hpp"

#include "ui_script.hpp"
#include "widgets.hpp"

#include "imgui.h"
#include "imgui_internal.h" // the dock builder

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace oe::editor_app {
namespace {

constexpr const char* kContextNames[] = {"map", "prototype", "lights", "preview"};

// The layout of one context as parts of the window: the viewport, the outliner over the properties
// on the right, and a strip below the viewport.
struct Shape {
    float right, outliner, bottom;
};
constexpr Shape kShapes[] = {{0.23f, 0.45f, 0.27f},  // map
                             {0.30f, 0.38f, 0.22f},  // prototype: long property lists
                             {0.28f, 0.38f, 0.32f},  // lights: the sequencer
                             {0.23f, 0.40f, 0.40f}}; // preview: the asset browser

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string s = path.u8string();
    return std::string(s.begin(), s.end());
}

std::filesystem::path to_path(std::string_view utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

} // namespace

EditorApp::Context EditorApp::context() const {
    if (lights_) {
        return lights_->vehicle() ? Context::Prototype : Context::Lights;
    }
    return view_is_map_ || view_path_.empty() ? Context::Map : Context::Preview;
}

// What follows "###" is all that ImGui keys a window by: each context keeps its own dock.
std::string EditorApp::window_name(const char* title) const {
    return std::string(title) + "###" + kContextNames[static_cast<std::size_t>(context())] + "/" + title;
}

void EditorApp::dock_space() {
    const ImGuiViewport* screen = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(screen->WorkPos);
    ImGui::SetNextWindowSize(screen->WorkSize);
    ImGui::SetNextWindowViewport(screen->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##editor", nullptr,
                 ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar(3);

    ImGuiID ids[std::size(kContextNames)];
    for (std::size_t i = 0; i < std::size(kContextNames); ++i) {
        ids[i] = ImHashStr((std::string("oe-editor layout ") + kContextNames[i]).c_str());
    }
    const auto at = static_cast<std::size_t>(context());
    if (std::exchange(reset_layout_, false)) {
        preferences_.show_outliner = preferences_.show_inspector = preferences_.show_assets = true;
        preferences_.show_log = false;
        for (const ImGuiID id : ids) {
            ImGui::DockBuilderRemoveNode(id);
        }
    }
    // The others keep their windows docked while they are not shown.
    for (std::size_t i = 0; i < std::size(kContextNames); ++i) {
        if (i != at && ImGui::DockBuilderGetNode(ids[i])) {
            ImGui::DockSpace(ids[i], ImVec2(0, 0), ImGuiDockNodeFlags_KeepAliveOnly);
        }
    }
    // No saved layout: the first time in this context.
    if (!ImGui::DockBuilderGetNode(ids[at])) {
        const Shape shape = kShapes[at];
        ImGui::DockBuilderAddNode(ids[at], ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(ids[at], screen->WorkSize);
        ImGuiID center = ids[at];
        ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, shape.right, nullptr, &center);
        const ImGuiID bottom =
            ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, shape.bottom, nullptr, &center);
        const ImGuiID outliner =
            ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, shape.outliner, nullptr, &right);
        const auto dock = [&](const char* title, ImGuiID node) {
            ImGui::DockBuilderDockWindow(window_name(title).c_str(), node);
        };
        dock("Viewport", center);
        dock("Outliner", outliner);
        dock("Properties", right);
        dock("Asset browser", bottom);
        dock("Sequencer", bottom);
        dock("Log", bottom);
        ImGui::DockBuilderGetNode(center)->LocalFlags |= ImGuiDockNodeFlags_NoTabBar;
        ImGui::DockBuilderFinish(ids[at]);
        // Of the tabs below.
        (context() == Context::Lights ? focus_sequencer_ : focus_assets_) = 2;
    }
    ImGui::DockSpace(ids[at], ImVec2(0, 0),
                     ImGuiDockNodeFlags_NoWindowMenuButton | ImGuiDockNodeFlags_NoCloseButton);
    ImGui::End();
}

void EditorApp::enter_prototype(bool lights) {
    if (!lights_) {
        edit_lights();
    }
    if (!lights_ || lights_->vehicle() == !lights) {
        return;
    }
    if (auto* d = marker_draft(true); lights && d && d->list != d->saved) {
        after_markers_ = [this] { lights_->vehicle_mode(false); };
    } else {
        lights_->vehicle_mode(!lights);
    }
}

// In the menu bar: what is being edited. A click goes there; on the present one, a prototype is closed.
void EditorApp::workspace_tabs() {
    const Context now = context();
    const bool prototype = can_edit_lights();
    ImGui::Separator();
    ImGui::BeginDisabled(now != Context::Map && preferences_.last_map.empty());
    if (toggle_button("Map", now == Context::Map) && now != Context::Map) {
        open_map(preferences_.last_map);
    }
    ui_mark("workspace.Map");
    ImGui::EndDisabled();
    tip("Edit the map");
    // From a map: what is selected on it, else what was open last.
    std::string wanted = preferences_.last_prototype;
    if (const editor::MapDocument* map = view_ && !prototype ? view_->document() : nullptr) {
        const editor::MapElement* e = map->find(map->selection().primary());
        if (e && editor::is_object_layer(e->layer) && !e->source.empty()) {
            wanted = e->source;
        }
    }
    const auto tab = [&](const char* label, Context mine, bool lights, const char* mark, const char* about) {
        ImGui::BeginDisabled(!prototype && wanted.empty());
        if (toggle_button(label, now == mine)) {
            if (!prototype) {
                edit_new_ = wanted;
                edit_new_lights_ = lights;
                show_model(edit_new_);
            } else if (now == mine) {
                ask_before_map([this] { close_lights_ = true; });
            } else {
                enter_prototype(lights);
            }
        }
        ui_mark(prototype ? mark : (std::string("workspace.") + label));
        ImGui::EndDisabled();
        tip(about);
    };
    tab("Prototype", Context::Prototype, false, "tool.Vehicle",
        "Edit the selected object's prototype, or the last one open. Click again to close it.");
    tab("Lights", Context::Lights, true, "tool.Lights", "Edit its lights. Click again to close them.");
}

void EditorApp::properties_window() {
    if (!preferences_.show_inspector) {
        return;
    }
    editor::MapDocument* map = view_ && !lights_ ? view_->document() : nullptr;
    // Selecting something shows its fields.
    const editor::ElementId selected = map ? map->selection().primary() : editor::ElementId{};
    if (selected != sidebar_selection_) {
        sidebar_selection_ = selected;
        if (selected != editor::ElementId{}) {
            sidebar_tab_ = SidebarTab::Object;
        }
    }
    if (const auto* d = current_markers(); d && !d->selected.empty()) {
        sidebar_tab_ = SidebarTab::Object;
    }
    if (ImGui::Begin(window_name("Properties").c_str())) {
        const bool has_map = context() == Context::Map;
        if (!has_map && sidebar_tab_ == SidebarTab::Map) {
            sidebar_tab_ = SidebarTab::Object;
        }
        const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
        const float tabs = has_map ? 3.0f : 2.0f;
        const float width = std::floor((ImGui::GetContentRegionAvail().x - gap * (tabs - 1)) / tabs);
        const auto tab = [&](SidebarTab t, const char* label, const char* id, const char* about) {
            const bool on = sidebar_tab_ == t;
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(on ? ImGuiCol_ButtonActive : ImGuiCol_Button));
            if (ImGui::Button(label, ImVec2(std::max(1.0f, width), 0))) {
                sidebar_tab_ = t;
            }
            ImGui::PopStyleColor();
            ui_mark(std::string("sidebar.") + id);
            tip(about);
        };
        tab(SidebarTab::Object, "Selection", "object", "What is selected");
        ImGui::SameLine(0, gap);
        if (has_map) {
            tab(SidebarTab::Map, "Map", "map", "Settings of the whole map  Shift+F9");
            ImGui::SameLine(0, gap);
        }
        tab(SidebarTab::History, "History", "history", "Undo steps: click one to go there");
        ImGui::Separator();
        ImGui::BeginChild("content");
        ui_mark_at("sidebar.content", ImGui::GetWindowPos().x + 40, ImGui::GetWindowPos().y + 60);
        switch (sidebar_tab_) {
        case SidebarTab::Object:
            inspector_content();
            break;
        case SidebarTab::Map:
            properties_content();
            break;
        case SidebarTab::History:
            history_content();
            break;
        }
        ImGui::EndChild();
    }
    ImGui::End();
}

// --- The session --------------------------------------------------------------------------------

void EditorApp::restore_session() {
    remember_ = true;
    if (!workspace_ && !switch_pending_ && !preferences_.last_project.empty()) {
        std::error_code error;
        const std::filesystem::path folder = to_path(preferences_.last_project);
        if (std::filesystem::is_directory(folder, error)) {
            if (const std::string message = open_mod(folder); !message.empty()) {
                log_.add(preferences_.last_project + ": " + message);
            }
        }
    }
}

void EditorApp::restore_view() {
    const bool map = preferences_.last_was_map;
    const std::string path = map ? preferences_.last_map : preferences_.last_prototype;
    if (!path.empty()) {
        if (!map) {
            edit_new_ = path, edit_new_lights_ = false;
        }
        show(path, map);
    }
}

void EditorApp::remember_session() {
    preferences_.tool = static_cast<std::uint32_t>(tool_settings_.tool);
    preferences_.tool_local = tool_settings_.local;
    preferences_.tool_snap = tool_settings_.snap;
    preferences_.tool_follow = tool_settings_.follow;
    preferences_.tool_grid = tool_settings_.grid;
    preferences_.grid_m = tool_settings_.grid_m;
    preferences_.angle_degrees = tool_settings_.angle_degrees;
    preferences_.asset_folders = browser_.folder_mode();
    preferences_.asset_kinds = browser_.kinds();
    preferences_.asset_icon = browser_.icon_size();
    preferences_.asset_from = static_cast<std::uint32_t>(browser_.from());
    preferences_.asset_folder = browser_.folder();
    if (!remember_) {
        return;
    }
    const editor::Project* p = workspace_ ? workspace_->project.get() : nullptr;
    preferences_.last_project = p ? to_utf8(p->folder()) : std::string();
    if (!view_ || view_path_.empty() || show_pending_ || !view_->loaded() || camera_pending_) {
        return;
    }
    preferences_.last_was_map = view_is_map_;
    (view_is_map_ ? preferences_.last_map : preferences_.last_prototype) = view_path_;
    const render::Camera& c = view_->scene().camera;
    char numbers[256];
    std::snprintf(numbers, sizeof numbers, "%.3f %.3f %.3f %.3f %.6f %.6f %.6f %.6f %d ",
                  static_cast<double>(c.pivot.x), static_cast<double>(c.pivot.y),
                  static_cast<double>(c.pivot.z), static_cast<double>(c.distance),
                  static_cast<double>(c.orientation.x), static_cast<double>(c.orientation.y),
                  static_cast<double>(c.orientation.z), static_cast<double>(c.orientation.w),
                  c.orthographic ? 1 : 0);
    preferences_.set_camera(view_path_, numbers);
}

// Once the view that was asked for is all there, the camera goes where it was left.
void EditorApp::restore_camera() {
    if (!camera_pending_ || !view_ || !view_->loaded()) {
        return;
    }
    camera_pending_ = false;
    const std::string saved = preferences_.camera(view_path_);
    float v[8];
    int ortho = 0;
    if (std::sscanf(saved.c_str(), "%f %f %f %f %f %f %f %f %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5],
                    &v[6], &v[7], &ortho) != 9 ||
        !(v[3] > 0)) {
        return;
    }
    render::Camera& c = view_->scene().camera;
    c.pivot = {v[0], v[1], v[2]};
    c.distance = v[3];
    c.orientation.x = v[4], c.orientation.y = v[5], c.orientation.z = v[6], c.orientation.w = v[7];
    c.orthographic = ortho != 0;
    controls_.reset();
}

} // namespace oe::editor_app
