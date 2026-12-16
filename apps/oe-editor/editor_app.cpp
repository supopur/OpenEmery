#include "editor_app.hpp"

#include "imgui.h"
#include "imgui_internal.h" // the dock builder

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace oe::editor_app {
namespace {

// Window names are how the saved layout finds them: changing one loses its place.
constexpr const char* kViewport = "Viewport";
constexpr const char* kOutliner = "Outliner";
constexpr const char* kInspector = "Inspector";
constexpr const char* kAssets = "Asset browser";
constexpr const char* kLog = "Log";

// The panels of the default layout around the viewport, as parts of the window.
void build_default_layout(ImGuiID dockspace, ImVec2 size) {
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, size);
    ImGuiID center = dockspace;
    const ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.17f, nullptr, &center);
    const ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.24f, nullptr, &center);
    const ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.27f, nullptr, &center);
    ImGui::DockBuilderDockWindow(kOutliner, left);
    ImGui::DockBuilderDockWindow(kInspector, right);
    ImGui::DockBuilderDockWindow(kAssets, bottom);
    ImGui::DockBuilderDockWindow(kLog, bottom);
    ImGui::DockBuilderDockWindow(kViewport, center);
    ImGui::DockBuilderFinish(dockspace);
}

float axis(ImGuiKey positive, ImGuiKey negative) {
    return (ImGui::IsKeyDown(positive) ? 1.0f : 0.0f) - (ImGui::IsKeyDown(negative) ? 1.0f : 0.0f);
}

} // namespace

EditorApp::EditorApp(drivers::Renderer& renderer, viewer::Scene& scene, editor::Preferences& preferences,
                     Log& log, std::string model_path)
    : renderer_(renderer), scene_(scene), preferences_(preferences), log_(log),
      model_path_(std::move(model_path)) {
    ImGuiStyle& style = ImGui::GetStyle();
    const float s = style.FontScaleDpi;
    style.FrameRounding = style.GrabRounding = style.TabRounding = 3 * s;
    style.WindowRounding = style.PopupRounding = 4 * s;
    style.WindowBorderSize = 1;
}

void EditorApp::frame(double time, float dt) {
    for (const auto& b : kModernKeys) {
        if (ImGui::Shortcut(b.chord, ImGuiInputFlags_RouteGlobal)) {
            run(b.action);
        }
    }
    menu_bar(); // before the dock space, which fills what the bar leaves
    dock_space();
    viewport_panel(time, dt);
    placeholder_panel(kOutliner, preferences_.show_outliner,
                      "No document.\nPlaced things are listed here once maps open (phase 0d).");
    placeholder_panel(kInspector, preferences_.show_inspector,
                      "Nothing selected.\nProperties appear here with documents (phase 0b).");
    placeholder_panel(kAssets, preferences_.show_assets,
                      "Not built yet (phase 0c).\nMod and base game assets are browsed here.");
    log_panel();
    about_popup();

    const ImVec2 size = ImGui::GetIO().DisplaySize;
    if (size.x >= 1 && size.y >= 1) { // not while minimized
        preferences_.window_width = static_cast<std::uint32_t>(size.x);
        preferences_.window_height = static_cast<std::uint32_t>(size.y);
    }
}

bool EditorApp::view_settled() const {
    const render::ShadowStats& shadows = scene_.last_shadow_frame().stats;
    return shadows.missing_tiles == 0 && !shadows.rebaking && !shadows.fading;
}

void EditorApp::run(Action action) {
    switch (action) {
    case Action::FrameSelection: // nothing can be selected yet: the same as all
    case Action::FrameAll:
        frame_scene();
        break;
    case Action::ResetLayout:
        reset_layout_ = true;
        break;
    case Action::Quit:
        quit_ = true;
        break;
    }
}

void EditorApp::frame_scene() {
    if (model_path_.empty()) {
        return;
    }
    const Aabb& b = scene_.world_bounds;
    const float x = b.max.x - b.min.x, y = b.max.y - b.min.y, z = b.max.z - b.min.z;
    scene_.camera.frame({b.min.x + x / 2, b.min.y + y / 2, b.min.z + z / 2},
                        std::max(1.0f, std::sqrt(x * x + y * y + z * z) / 2));
}

void EditorApp::menu_item(Action action) {
    const KeyBinding& b = binding(action);
    if (ImGui::MenuItem(b.label, key_text(b.chord).c_str())) {
        run(action);
    }
}

void EditorApp::menu_bar() {
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    if (ImGui::BeginMenu("File")) {
        menu_item(Action::Quit);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem(kViewport, nullptr, &preferences_.show_viewport);
        ImGui::MenuItem(kOutliner, nullptr, &preferences_.show_outliner);
        ImGui::MenuItem(kInspector, nullptr, &preferences_.show_inspector);
        ImGui::MenuItem(kAssets, nullptr, &preferences_.show_assets);
        ImGui::MenuItem(kLog, nullptr, &preferences_.show_log);
        ImGui::Separator();
        menu_item(Action::FrameAll);
        menu_item(Action::ResetLayout);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("About")) {
            open_about_ = true;
        }
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

void EditorApp::dock_space() {
    const ImGuiID id = ImHashStr("oe-editor dockspace");
    const ImGuiViewport* window = ImGui::GetMainViewport();
    if (reset_layout_) {
        preferences_.show_viewport = preferences_.show_outliner = preferences_.show_inspector =
            preferences_.show_assets = preferences_.show_log = true;
    }
    // No saved layout: the first run, or a settings file without one.
    if (reset_layout_ || !ImGui::DockBuilderGetNode(id)) {
        build_default_layout(id, window->WorkSize);
        reset_layout_ = false;
    }
    ImGui::DockSpaceOverViewport(id, window);
}

void EditorApp::viewport_panel(double time, float dt) {
    if (!preferences_.show_viewport) {
        return;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool visible = ImGui::Begin(kViewport, &preferences_.show_viewport,
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    const ImVec2 size = ImGui::GetContentRegionAvail();
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    const auto width = static_cast<std::uint32_t>(std::max(0.0f, size.x * scale.x));
    const auto height = static_cast<std::uint32_t>(std::max(0.0f, size.y * scale.y));
    if (visible && width > 0 && height > 0) {
        const ImVec2 from = ImGui::GetCursorScreenPos();
        const ImVec2 to(from.x + size.x, from.y + size.y);
        // A button over the whole panel keeps drags in the viewport (they would move the window).
        ImGui::InvisibleButton("view", size,
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                   ImGuiButtonFlags_MouseButtonMiddle);
        control_camera(dt);

        const float aspect = static_cast<float>(width) / static_cast<float>(height);
        scene_.advance_sun(dt);
        scene_.update(renderer_, time * 1000);
        const auto* shadows = scene_.shadow_frame(aspect, height, dt);
        const auto params = scene_.frame(aspect);
        const auto picture =
            renderer_.draw_to_view(0, params, scene_.visible(aspect), width, height, shadows);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (picture) {
            draw->AddImage(ImTextureRef(static_cast<ImTextureID>(*picture)), from, to);
        } else if (picture.error().message != view_error_) {
            view_error_ = picture.error().message;
            log_.add("viewport: " + view_error_);
        }
        const float pad = ImGui::GetStyle().ItemSpacing.x;
        draw->AddText(ImVec2(from.x + pad, from.y + pad), IM_COL32(230, 230, 230, 220),
                      model_path_.empty() ? "No model. Start with: oe-editor <game dir> [mod dir] <file.v3o>"
                                          : model_path_.c_str());
    }
    ImGui::End();
}

// Left drag (also with Alt): orbit. Middle drag: pan. Wheel: zoom. Right drag: look around, and
// WASD flies, Q and E down and up, Shift faster.
void EditorApp::control_camera(float dt) {
    const ImGuiIO& io = ImGui::GetIO();
    render::OrbitCamera& camera = scene_.camera;
    if (ImGui::IsItemActive()) { // a button went down here and is still held
        if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
            camera.look(io.MouseDelta.x, io.MouseDelta.y);
            // At the pace of what is looked at, and never so slow that a close-up cannot leave.
            const float pace =
                std::max(camera.distance, scene_.zoom_min * 4) * dt * (io.KeyShift ? 2.5f : 0.8f);
            camera.fly(axis(ImGuiKey_D, ImGuiKey_A) * pace, axis(ImGuiKey_W, ImGuiKey_S) * pace,
                       axis(ImGuiKey_E, ImGuiKey_Q) * pace);
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
            camera.drag_pan(io.MouseDelta.x, io.MouseDelta.y);
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            camera.drag_orbit(io.MouseDelta.x, io.MouseDelta.y);
        }
    }
    if (ImGui::IsItemHovered() && io.MouseWheel != 0) {
        camera.zoom(io.MouseWheel, scene_.zoom_min, scene_.zoom_max);
    }
}

void EditorApp::placeholder_panel(const char* name, bool& open, const char* text) {
    if (!open) {
        return;
    }
    if (ImGui::Begin(name, &open)) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", text);
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
}

void EditorApp::log_panel() {
    if (!preferences_.show_log) {
        return;
    }
    if (ImGui::Begin(kLog, &preferences_.show_log, ImGuiWindowFlags_HorizontalScrollbar)) {
        const bool at_end = ImGui::GetScrollY() >= ImGui::GetScrollMaxY();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(log_.lines().size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                ImGui::TextUnformatted(log_.lines()[static_cast<std::size_t>(i)].c_str());
            }
        }
        if (at_end) {
            ImGui::SetScrollHereY(1.0f);
        }
    }
    ImGui::End();
}

void EditorApp::about_popup() {
    if (open_about_) {
        ImGui::OpenPopup("About oe-editor");
        open_about_ = false;
    }
    if (ImGui::BeginPopupModal("About oe-editor", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("oe-editor, the editor of OpenEmery");
        ImGui::Text("Renderer: %s. Dear ImGui %s.", renderer_.backend().c_str(), ImGui::GetVersion());
        ImGui::TextUnformatted("OpenEmery ships no game data: you supply your own copy of the game.");
        ImGui::Spacing();
        if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

} // namespace oe::editor_app
