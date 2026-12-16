#include "editor_app.hpp"

#include "imgui.h"
#include "imgui_internal.h" // the dock builder

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace oe::editor_app {
namespace {

// Window names are how the saved layout finds them: changing one loses its place.
constexpr const char* kViewport = "Viewport";
constexpr const char* kOutliner = "Outliner";
constexpr const char* kInspector = "Inspector";
constexpr const char* kAssets = "Asset browser";
constexpr const char* kLog = "Log";
constexpr const char* kHistory = "History";

// The panels of the default layout around the viewport, as parts of the window.
void build_default_layout(ImGuiID dockspace, ImVec2 size) {
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, size);
    ImGuiID center = dockspace;
    const ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.17f, nullptr, &center);
    const ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.24f, nullptr, &center);
    const ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.27f, nullptr, &center);
    ImGuiID upper_right = right;
    const ImGuiID lower_right =
        ImGui::DockBuilderSplitNode(upper_right, ImGuiDir_Down, 0.5f, nullptr, &upper_right);
    ImGui::DockBuilderDockWindow(kOutliner, left);
    ImGui::DockBuilderDockWindow(kInspector, upper_right);
    ImGui::DockBuilderDockWindow(kHistory, lower_right);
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
                     Log& log, std::string model_path, std::unique_ptr<editor::OpenDocument> document)
    : renderer_(renderer), scene_(scene), preferences_(preferences), log_(log),
      model_path_(std::move(model_path)), document_(std::move(document)) {
    ImGuiStyle& style = ImGui::GetStyle();
    const float s = style.FontScaleDpi;
    style.FrameRounding = style.GrabRounding = style.TabRounding = 3 * s;
    style.WindowRounding = style.PopupRounding = 4 * s;
    style.WindowBorderSize = 1;
}

void EditorApp::frame(double time, float dt) {
    const bool asking = ask_unsaved_ || (document_ && document_->recovery_available());
    for (const auto& b : kModernKeys) {
        const bool edit = b.action == Action::Undo || b.action == Action::Redo || b.action == Action::Delete;
        // A text field keeps its own undo and delete.
        if (asking || (edit && ImGui::GetIO().WantTextInput)) {
            continue;
        }
        const ImGuiInputFlags repeat =
            b.action == Action::Undo || b.action == Action::Redo ? ImGuiInputFlags_Repeat : 0;
        if (ImGui::Shortcut(b.chord, ImGuiInputFlags_RouteGlobal | repeat)) {
            run(b.action);
        }
    }
    menu_bar(); // before the dock space, which fills what the bar leaves
    dock_space();
    viewport_panel(time, dt);
    outliner_panel();
    inspector_panel();
    history_panel();
    placeholder_panel(kAssets, preferences_.show_assets,
                      "Not built yet (phase 0c).\nMod and base game assets are browsed here.");
    log_panel();
    about_popup();
    recovery_popup();
    unsaved_popup();
    if (document_) {
        document_->tick(time);
        for (const auto& problem : document_->take_problems()) {
            log_.add(problem);
        }
    }
    update_title();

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
    case Action::Save:
        save();
        break;
    case Action::Undo:
        if (editable()) {
            document_->history().undo();
        }
        break;
    case Action::Redo:
        if (editable()) {
            document_->history().redo();
        }
        break;
    case Action::Delete:
        delete_selected();
        break;
    case Action::FrameSelection: // nothing can be selected yet: the same as all
    case Action::FrameAll:
        frame_scene();
        break;
    case Action::ResetLayout:
        reset_layout_ = true;
        break;
    case Action::Quit:
        request_quit();
        break;
    }
}

void EditorApp::request_quit() {
    if (document_ && document_->dirty() && !document_->recovery_available()) {
        ask_unsaved_ = true;
    } else {
        quit_ = true;
    }
}

editor::TestDocument* EditorApp::editable() {
    if (!document_ || document_->recovery_available()) {
        return nullptr;
    }
    return static_cast<editor::TestDocument*>(&document_->document()); // the only kind opened yet
}

bool EditorApp::save() {
    if (!document_) {
        return false;
    }
    if (auto r = document_->save(); !r) {
        log_.add("save: " + r.error().message);
        return false;
    }
    log_.add("saved " + document_->file().filename().string());
    return true;
}

void EditorApp::add_marker() {
    editor::TestDocument* d = editable();
    if (!d) {
        return;
    }
    const std::size_t n = d->markers().size() + 1;
    document_->history().seal();
    document_->history().push(editor::add_marker(
        {editor::make_element_id(), "Marker " + std::to_string(n), static_cast<float>(n) * 10, 0}));
}

void EditorApp::delete_selected() {
    editor::TestDocument* d = editable();
    if (!d || d->selection().empty()) {
        return;
    }
    const std::vector<editor::ElementId> ids(d->selection().ids().begin(), d->selection().ids().end());
    editor::CommandStack& history = document_->history();
    history.seal();
    if (ids.size() > 1) {
        history.begin("Delete " + std::to_string(ids.size()) + " markers");
    }
    for (const editor::ElementId id : ids) {
        history.push(editor::remove_marker(*d, id));
    }
    history.end(); // does nothing without begin()
}

void EditorApp::make_test_edits() {
    editor::TestDocument* d = editable();
    if (!d) {
        return;
    }
    editor::CommandStack& history = document_->history();
    for (int i = 0; i < 3; ++i) {
        add_marker();
    }
    const editor::ElementId first = d->markers()[0].id, second = d->markers()[1].id;
    history.seal();
    for (int i = 1; i <= 20; ++i) { // a drag: one step
        const float x = d->find(first)->x, y = static_cast<float>(i) * 4;
        history.push(editor::move_marker(*d, first, x, y));
    }
    history.seal();
    history.push(editor::rename_marker(*d, first, "Hydrant"));
    d->selection().set(second);
    delete_selected();
    history.undo();
    d->selection().set(first);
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
        ImGui::BeginDisabled(!document_);
        menu_item(Action::Save);
        ImGui::EndDisabled();
        menu_item(Action::Quit);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        editor::CommandStack* history = editable() ? &document_->history() : nullptr;
        const bool undo = history && history->can_undo(), redo = history && history->can_redo();
        const std::string undo_text = undo ? "Undo " + history->label(history->position() - 1) : "Undo";
        const std::string redo_text = redo ? "Redo " + history->label(history->position()) : "Redo";
        if (ImGui::MenuItem(undo_text.c_str(), key_text(binding(Action::Undo).chord).c_str(), false, undo)) {
            run(Action::Undo);
        }
        if (ImGui::MenuItem(redo_text.c_str(), key_text(binding(Action::Redo).chord).c_str(), false, redo)) {
            run(Action::Redo);
        }
        ImGui::Separator();
        ImGui::BeginDisabled(!history || document_->document().selection().empty());
        menu_item(Action::Delete);
        ImGui::EndDisabled();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem(kViewport, nullptr, &preferences_.show_viewport);
        ImGui::MenuItem(kOutliner, nullptr, &preferences_.show_outliner);
        ImGui::MenuItem(kInspector, nullptr, &preferences_.show_inspector);
        ImGui::MenuItem(kAssets, nullptr, &preferences_.show_assets);
        ImGui::MenuItem(kLog, nullptr, &preferences_.show_log);
        ImGui::MenuItem(kHistory, nullptr, &preferences_.show_history);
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
    if (document_) {
        ImGui::Separator();
        const std::string name = document_->file().filename().string() + (document_->dirty() ? "*" : "");
        ImGui::TextDisabled("%s", name.c_str());
    }
    ImGui::EndMainMenuBar();
}

void EditorApp::update_title() {
    std::string title = "oe-editor";
    if (document_) {
        title += " - " + document_->file().filename().string() + (document_->dirty() ? "*" : "");
    }
    if (title != title_) {
        title_ = std::move(title);
        renderer_.set_title(title_.c_str());
    }
}

void EditorApp::dock_space() {
    const ImGuiID id = ImHashStr("oe-editor dockspace");
    const ImGuiViewport* window = ImGui::GetMainViewport();
    if (reset_layout_) {
        preferences_.show_viewport = preferences_.show_outliner = preferences_.show_inspector =
            preferences_.show_assets = preferences_.show_log = preferences_.show_history = true;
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

void EditorApp::outliner_panel() {
    if (!preferences_.show_outliner) {
        return;
    }
    if (ImGui::Begin(kOutliner, &preferences_.show_outliner)) {
        if (editor::TestDocument* d = editable()) {
            if (ImGui::Button("Add marker")) {
                add_marker();
            }
            ImGui::Separator();
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(d->markers().size()));
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const auto& m = d->markers()[static_cast<std::size_t>(i)];
                    ImGui::PushID(i);
                    if (ImGui::Selectable(m.name.c_str(), d->selection().contains(m.id))) {
                        ImGui::GetIO().KeyCtrl ? d->selection().toggle(m.id) : d->selection().set(m.id);
                    }
                    ImGui::PopID();
                }
            }
        } else {
            ImGui::TextDisabled("No document.\nPlaced things are listed here once maps open (phase 0d).");
        }
    }
    ImGui::End();
}

void EditorApp::inspector_panel() {
    if (!preferences_.show_inspector) {
        return;
    }
    if (ImGui::Begin(kInspector, &preferences_.show_inspector)) {
        editor::TestDocument* d = editable();
        const auto* marker = d ? d->find(d->selection().primary()) : nullptr;
        // A name being typed is finished even when the click that ends it selects something else.
        if (d && (marker || name_active_)) {
            if (!name_active_) {
                name_target_ = marker->id;
                std::snprintf(name_edit_.data(), name_edit_.size(), "%s", marker->name.c_str());
            }
            editor::CommandStack& history = document_->history();
            ImGui::InputText("Name", name_edit_.data(), name_edit_.size());
            name_active_ = ImGui::IsItemActive();
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                const auto* target = d->find(name_target_);
                if (target && target->name != name_edit_.data()) {
                    history.seal();
                    history.push(editor::rename_marker(*d, name_target_, name_edit_.data()));
                }
            }
            if (const auto* m = d->find(d->selection().primary())) {
                float position[2] = {m->x, m->y};
                const bool changed = ImGui::DragFloat2("Position", position);
                if (ImGui::IsItemActivated()) {
                    history.seal(); // every drag is a step of its own
                }
                if (changed) {
                    history.push(editor::move_marker(*d, m->id, position[0], position[1]));
                }
                if (ImGui::IsItemDeactivated()) {
                    history.seal();
                }
                ImGui::TextDisabled("id %s", editor::to_string(d->selection().primary()).c_str());
                if (ImGui::Button("Delete")) {
                    delete_selected();
                }
            }
        } else {
            name_active_ = false;
            ImGui::TextDisabled("Nothing selected.");
        }
    }
    ImGui::End();
}

// Every step, the present one highlighted and the undone ones grey; a click goes there.
void EditorApp::history_panel() {
    if (!preferences_.show_history) {
        return;
    }
    if (ImGui::Begin(kHistory, &preferences_.show_history)) {
        if (editable()) {
            editor::CommandStack& history = document_->history();
            const std::size_t position = history.position();
            std::size_t target = position;
            ImGui::BeginChild("steps", ImVec2(0, -ImGui::GetTextLineHeightWithSpacing()));
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(history.size() + 1));
            const bool follow = position != history_shown_;
            if (follow) {
                clipper.IncludeItemByIndex(static_cast<int>(position));
            }
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const auto at = static_cast<std::size_t>(i);
                    std::string text = at == 0 ? std::string("Opened") : history.label(at - 1);
                    if (history.saved_at(at)) {
                        text += "  (saved)";
                    }
                    ImGui::PushID(i);
                    ImGui::PushStyleColor(
                        ImGuiCol_Text,
                        ImGui::GetStyleColorVec4(at > position ? ImGuiCol_TextDisabled : ImGuiCol_Text));
                    if (ImGui::Selectable(text.c_str(), at == position)) {
                        target = at;
                    }
                    ImGui::PopStyleColor();
                    if (follow && at == position) {
                        ImGui::SetScrollHereY();
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
            history_shown_ = position;
            ImGui::TextDisabled("%zu steps, %zu KB, %zu on disk", history.size(),
                                history.memory_used() / 1024, history.steps_on_disk());
            history.jump(target); // after the list: it changes what the list shows
        } else {
            ImGui::TextDisabled("No document.");
        }
    }
    ImGui::End();
}

void EditorApp::recovery_popup() {
    constexpr const char* kTitle = "Unsaved changes of an earlier run";
    if (!document_ || !document_->recovery_available()) {
        return;
    }
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const std::size_t changes = document_->recovery_changes();
        ImGui::Text("%s has %zu change%s that %s never saved.", document_->file().filename().string().c_str(),
                    changes, changes == 1 ? "" : "s", changes == 1 ? "was" : "were");
        ImGui::Spacing();
        if (ImGui::Button("Recover")) {
            log_.add(document_->recover());
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard")) {
            document_->discard_recovery();
            log_.add("unsaved changes discarded (kept as journal.discarded)");
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void EditorApp::unsaved_popup() {
    constexpr const char* kTitle = "Save changes?";
    if (!ask_unsaved_) {
        return;
    }
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s has unsaved changes.", document_->file().filename().string().c_str());
        ImGui::Spacing();
        bool done = false;
        if (ImGui::Button("Save")) {
            quit_ = save();
            done = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Don't save")) {
            document_->discard_changes();
            quit_ = done = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            done = true;
        }
        if (done) {
            ask_unsaved_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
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
