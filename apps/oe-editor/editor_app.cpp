#include "editor_app.hpp"

#include "imgui.h"
#include "imgui_internal.h" // the dock builder

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <utility>

namespace oe::editor_app {
namespace {

// Window names are how the saved layout finds them: changing one loses its place.
constexpr const char* kViewport = "Viewport";
constexpr const char* kOutliner = "Outliner";
constexpr const char* kInspector = "Inspector";
constexpr const char* kAssets = "Asset browser";
constexpr const char* kLog = "Log";
constexpr const char* kHistory = "History";

std::filesystem::path to_path(std::string_view utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string s = path.u8string();
    return std::string(s.begin(), s.end());
}

// The panels of the default layout around the viewport, as parts of the window.
void build_default_layout(ImGuiID dockspace, ImVec2 size) {
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, size);
    ImGuiID center = dockspace;
    const ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.17f, nullptr, &center);
    const ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.24f, nullptr, &center);
    const ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.42f, nullptr, &center);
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
                     Log& log, std::string model_path, WorkspaceSetup setup)
    : renderer_(renderer), scene_(scene), preferences_(preferences), log_(log),
      model_path_(std::move(model_path)), setup_(std::move(setup)) {
    ImGuiStyle& style = ImGui::GetStyle();
    const float s = style.FontScaleDpi;
    style.FrameRounding = style.GrabRounding = style.TabRounding = 3 * s;
    style.WindowRounding = style.PopupRounding = 4 * s;
    style.WindowBorderSize = 1;
}

std::string EditorApp::open_mod(const std::filesystem::path& folder) {
    auto project = editor::Project::open(folder, setup_.cache_root);
    if (!project) {
        return project.error().message;
    }
    ask_before([this, opened = std::make_shared<std::unique_ptr<editor::Project>>(std::move(*project))] {
        next_project_ = std::move(*opened);
        switch_pending_ = true;
        preferences_.add_recent_mod(to_utf8(next_project_->folder()));
        if (!in_frame_) {
            switch_workspace();
        }
    });
    return {};
}

void EditorApp::start() {
    if (!workspace_) {
        switch_pending_ = true;
        switch_workspace();
    }
}

void EditorApp::switch_workspace() {
    if (!std::exchange(switch_pending_, false)) {
        return;
    }
    if (document_ != own_document_.get()) {
        document_ = own_document_.get(); // the project's goes with it
    }
    name_active_ = false;
    browser_.reset();
    workspace_.reset(); // before the next: it lets go of locks and pictures
    workspace_ = std::make_unique<Workspace>(renderer_, setup_, std::move(next_project_));
    if (const editor::Project* p = workspace_->project.get()) {
        log_.add("opened " + p->info().name + " (" + to_utf8(p->folder()) + ")" +
                 (p->note().empty() ? "" : ", " + p->note()));
    }
}

void EditorApp::open_test_document(const std::filesystem::path& file) {
    std::error_code error;
    const std::filesystem::path absolute = std::filesystem::absolute(file, error).lexically_normal();
    editor::Project* project = workspace_ ? workspace_->project.get() : nullptr;
    if (project && !project->read_only()) {
        const std::filesystem::path inside = absolute.lexically_relative(project->folder());
        if (!inside.empty() && *inside.begin() != "..") {
            auto opened = project->open_document(std::make_unique<editor::TestDocument>(), inside);
            if (opened) {
                document_ = *opened;
            } else {
                log_.add(opened.error().message);
            }
            return;
        }
    }
    auto opened = editor::OpenDocument::open(std::make_unique<editor::TestDocument>(), absolute, {});
    if (opened) {
        own_document_ = std::move(*opened);
        document_ = own_document_.get();
    } else {
        log_.add(opened.error().message);
    }
}

void EditorApp::ask_before(std::function<void()> then) {
    if (document_ && document_->dirty() && !document_->recovery_available()) {
        ask_unsaved_ = true;
        after_ask_ = std::move(then);
    } else {
        then();
    }
}

void EditorApp::frame(double time, float dt) {
    // Before anything is shown: another mod, and pictures that are let go.
    switch_workspace();
    in_frame_ = true;
    if (workspace_) {
        if (workspace_->refresh() && workspace_->scan->done() && !workspace_->roots.empty()) {
            char line[160];
            std::snprintf(line, sizeof line, "assets: %zu, read in %.1f s (listed in %.1f s)",
                          workspace_->index->size(), workspace_->scan->total_seconds(),
                          workspace_->scan->list_seconds());
            log_.add(line);
        }
        workspace_->thumbnails->new_frame();
    }
    if (auto chosen = renderer_.take_chosen_folder(); chosen && dialog_ != Dialog::None) {
        std::snprintf(folder_edit_.data(), folder_edit_.size(), "%s", chosen->c_str());
    }
    const bool asking =
        ask_unsaved_ || dialog_ != Dialog::None || (document_ && document_->recovery_available());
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
    asset_panel();
    log_panel();
    if (focus_assets_ > 0 && --focus_assets_ == 0 && preferences_.show_assets) {
        ImGui::SetWindowFocus(kAssets);
    }
    mod_dialog();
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
    if (workspace_) {
        workspace_->thumbnails->update(8);
    }
    in_frame_ = false;

    const ImVec2 size = ImGui::GetIO().DisplaySize;
    if (size.x >= 1 && size.y >= 1) { // not while minimized
        preferences_.window_width = static_cast<std::uint32_t>(size.x);
        preferences_.window_height = static_cast<std::uint32_t>(size.y);
    }
}

bool EditorApp::view_settled() const {
    if (workspace_ && !workspace_->roots.empty() &&
        (!workspace_->scan->done() || !workspace_->index || !workspace_->thumbnails->idle())) {
        return false;
    }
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
    ask_before([this] { quit_ = true; });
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
        mod_menu();
        ImGui::Separator();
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
    if (const editor::Project* p = workspace_ ? workspace_->project.get() : nullptr) {
        ImGui::Separator();
        ImGui::TextDisabled("%s%s%s%s", p->info().name.c_str(), p->info().version.empty() ? "" : " ",
                            p->info().version.c_str(), p->read_only() ? " (read only)" : "");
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
    if (const editor::Project* p = workspace_ ? workspace_->project.get() : nullptr) {
        title += " - " + p->info().name;
    }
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
        show_assets(); // of the tabs at the bottom, not the log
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

void EditorApp::asset_panel() {
    if (!preferences_.show_assets) {
        return;
    }
    if (ImGui::Begin(kAssets, &preferences_.show_assets)) {
        browser_.draw(workspace_.get());
    }
    ImGui::End();
}

void EditorApp::mod_menu() {
    if (ImGui::MenuItem("New mod...")) {
        show_dialog(true);
    }
    if (ImGui::MenuItem("Open mod...")) {
        show_dialog(false);
    }
    if (ImGui::BeginMenu("Recent mods", !preferences_.recent_mods.empty())) {
        const std::vector<std::string> recent = preferences_.recent_mods; // opening reorders it
        for (const auto& folder : recent) {
            if (ImGui::MenuItem(folder.c_str())) {
                if (const std::string error = open_mod(to_path(folder)); !error.empty()) {
                    log_.add(folder + ": " + error);
                }
            }
        }
        ImGui::EndMenu();
    }
    const bool open = workspace_ && workspace_->project;
    if (ImGui::MenuItem("Close mod", nullptr, false, open)) {
        ask_before([this] { switch_pending_ = true; });
    }
}

void EditorApp::show_dialog(bool create) {
    dialog_ = create ? Dialog::NewMod : Dialog::OpenMod;
    dialog_error_.clear();
    if (!version_edit_[0]) {
        std::snprintf(version_edit_.data(), version_edit_.size(), "0.1.0");
    }
}

std::string EditorApp::create_mod() {
    model::ModInfo info;
    info.id = id_edit_.data();
    info.name = mod_name_edit_[0] ? mod_name_edit_.data() : id_edit_.data();
    info.version = version_edit_.data();
    info.author = author_edit_.data();
    info.info = info_edit_.data();
    auto project = editor::Project::create(to_path(folder_edit_.data()), info);
    if (!project) {
        return project.error().message;
    }
    return open_mod((*project)->folder());
}

void EditorApp::mod_dialog() {
    if (dialog_ == Dialog::None) {
        return;
    }
    const bool create = dialog_ == Dialog::NewMod;
    const char* title = create ? "New mod" : "Open mod";
    if (!ImGui::IsPopupOpen(title)) {
        ImGui::OpenPopup(title);
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(36 * em, 0));
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_NoResize)) {
        return;
    }
    ImGui::TextDisabled("%s",
                        create ? "A folder that is new or empty:" : "A mod project or a legacy mod folder:");
    ImGui::SetNextItemWidth(-7 * em);
    ImGui::InputText("##folder", folder_edit_.data(), folder_edit_.size());
    ImGui::SameLine();
    if (ImGui::Button("Browse...")) {
        renderer_.choose_folder(folder_edit_.data());
    }
    if (create) {
        ImGui::InputText("Id", id_edit_.data(), id_edit_.size());
        ImGui::SetItemTooltip("Letters, digits and '_'");
        ImGui::InputText("Name", mod_name_edit_.data(), mod_name_edit_.size());
        ImGui::InputText("Version", version_edit_.data(), version_edit_.size());
        ImGui::InputText("Author", author_edit_.data(), author_edit_.size());
        ImGui::InputText("Description", info_edit_.data(), info_edit_.size());
    }
    if (!dialog_error_.empty()) {
        ImGui::TextWrapped("%s", dialog_error_.c_str());
    }
    ImGui::Spacing();
    bool close = false;
    if (ImGui::Button(create ? "Create" : "Open")) {
        dialog_error_ = create ? create_mod() : open_mod(to_path(folder_edit_.data()));
        close = dialog_error_.empty();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        close = true;
    }
    if (close) {
        dialog_ = Dialog::None;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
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
        bool go_on = false;
        if (ImGui::Button("Save")) {
            go_on = save();
            done = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Don't save")) {
            document_->discard_changes();
            go_on = done = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            done = true;
        }
        if (done) {
            ask_unsaved_ = false;
            const std::function<void()> then = std::exchange(after_ask_, nullptr);
            if (go_on && then) {
                then();
            }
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
