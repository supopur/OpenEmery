#include "editor_app.hpp"

#include "ui_script.hpp"

#include "imgui.h"
#include "imgui_internal.h" // the dock builder

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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

EditorApp::EditorApp(drivers::Renderer& renderer, editor::Preferences& preferences, Log& log,
                     WorkspaceSetup setup)
    : renderer_(renderer), preferences_(preferences), log_(log), setup_(std::move(setup)) {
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
    view_.reset(); // it reads the workspace's files
    renderer_.release_scene();
    workspace_.reset(); // before the next: it lets go of locks and pictures
    workspace_ = std::make_unique<Workspace>(renderer_, setup_, std::move(next_project_));
    if (const editor::Project* p = workspace_->project.get()) {
        log_.add("opened " + p->info().name + " (" + to_utf8(p->folder()) + ")" +
                 (p->note().empty() ? "" : ", " + p->note()));
    }
    show_pending_ = true; // the same model or map, from the new files
    load_view();
}

void EditorApp::show(const std::string& path, bool map) {
    view_path_ = path;
    view_is_map_ = map;
    show_pending_ = true;
    if (!in_frame_) {
        load_view();
    }
}

void EditorApp::load_view() {
    if (!workspace_ || !std::exchange(show_pending_, false)) {
        return;
    }
    const auto fresh = [&] {
        view_.reset();
        renderer_.release_scene();
        view_ = std::make_unique<MapView>(renderer_, workspace_->files);
    };
    fresh();
    outliner_dirty_ = true;
    outliner_shows_ = {};
    last_pick_ = {-1, -1};
    outliner_open_.fill(false);
    if (view_path_.empty()) {
        return;
    }
    const auto r = view_is_map_ ? view_->open_map(view_path_) : view_->show_model(view_path_);
    if (!r) {
        log_.add(view_path_ + ": " + r.error().message);
        view_path_.clear();
        fresh();
        return;
    }
    if (!view_is_map_) {
        log_.add("showing " + view_path_);
    }
    for (const auto& note : view_->scene().notes) {
        log_.add(note);
    }
}

std::string EditorApp::project_folder() const {
    const editor::Project* p = workspace_ ? workspace_->project.get() : nullptr;
    return p ? to_utf8(p->folder()) : std::string();
}

std::string EditorApp::selected_name() const {
    if (const editor::MapDocument* d = view_ ? view_->document() : nullptr) {
        const editor::MapElement* e = d->find(d->selection().primary());
        return e ? e->label : std::string();
    }
    if (document_) {
        const auto& d = static_cast<const editor::TestDocument&>(document_->document());
        const auto* m = d.find(document_->document().selection().primary());
        return m ? m->name : std::string();
    }
    return {};
}

std::vector<std::string> EditorApp::map_paths() const {
    std::vector<std::string> out;
    if (!assets_listed()) {
        return out;
    }
    for (const bool mod : {true, false}) { // the mod's own first
        for (const editor::Asset& a : workspace_->index->assets()) {
            if (a.kind == model::AssetKind::Map && a.mod == mod) {
                out.push_back(editor::asset_vfs_path(a));
            }
        }
    }
    return out;
}

bool EditorApp::assets_listed() const {
    return workspace_ && workspace_->index;
}

void EditorApp::select(editor::ElementId id, bool toggle) {
    editor::MapDocument* d = view_ ? view_->document() : nullptr;
    if (!d) {
        return;
    }
    if (toggle) {
        d->selection().toggle(id);
    } else {
        d->selection().set(id);
    }
}

bool EditorApp::select_element(const std::string& words) {
    editor::MapDocument* d = view_ ? view_->document() : nullptr;
    if (!d) {
        return false;
    }
    std::vector<std::uint32_t> found;
    d->search(words, found);
    if (found.empty()) {
        return false;
    }
    const editor::ElementId id = d->elements()[found.front()].id;
    d->selection().set(id);
    view_->frame_element(id);
    return true;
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
    // Before anything is shown: another mod, model or map, and pictures that are let go.
    switch_workspace();
    load_view();
    in_frame_ = true;
    if (workspace_) {
        if (workspace_->refresh() && workspace_->scan->done() && !workspace_->roots.empty()) {
            char line[160];
            std::snprintf(line, sizeof line, "assets: %zu, read in %.1f s (listed in %.1f s)",
                          workspace_->index->size(), workspace_->scan->total_seconds(),
                          workspace_->scan->list_seconds());
            log_.add(line);
            std::size_t broken = 0;
            for (const editor::Asset& a : workspace_->index->assets()) {
                if (a.broken && ++broken <= 20) {
                    log_.add(std::string(a.mod ? "mod " : "game ") + a.path +
                             " cannot be read: " + a.problem);
                }
            }
            if (broken > 20) {
                log_.add(std::to_string(broken - 20) + " more files cannot be read");
            }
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
    if (const std::string map = browser_.take_open_map(); !map.empty()) {
        open_map(map);
    }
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
    if (!view_loaded()) {
        return false;
    }
    if (!view_) {
        return true;
    }
    const render::ShadowStats& shadows = view_->scene().last_shadow_frame().stats;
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
    case Action::FrameSelection:
        if (const editor::MapDocument* d = view_ ? view_->document() : nullptr;
            d && !d->selection().empty()) {
            view_->frame_element(d->selection().primary());
            break;
        }
        [[fallthrough]]; // nothing selected: everything
    case Action::FrameAll:
        if (view_ && !view_path_.empty()) {
            view_->frame_all();
        }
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

void EditorApp::menu_item(Action action) {
    const KeyBinding& b = binding(action);
    if (ImGui::MenuItem(b.label, key_text(b.chord).c_str())) {
        run(action);
    }
    ui_mark(std::string("action.") + b.label);
}

void EditorApp::menu_bar() {
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    const bool file = ImGui::BeginMenu("File");
    ui_mark("menu.file");
    if (file) {
        mod_menu();
        ImGui::Separator();
        map_menu();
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
        layer_menu();
        menu_item(Action::FrameSelection);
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
    if (view_ && view_->document()) {
        ImGui::Separator();
        ImGui::TextDisabled("%s (view only)", view_path_.c_str());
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
    if (view_ && view_->document()) {
        title += " - " + view_path_;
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
    if (view_) {
        view_->pump(10, log_); // also while the panel is closed or covered
    }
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
    if (visible && view_ && width > 0 && height > 0) {
        viewer::Scene& scene = view_->scene();
        const ImVec2 from = ImGui::GetCursorScreenPos();
        const ImVec2 to(from.x + size.x, from.y + size.y);
        // A button over the whole panel keeps drags in the viewport (they would move the window).
        ImGui::InvisibleButton("view", size,
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                   ImGuiButtonFlags_MouseButtonMiddle);
        ui_mark("viewport");
        control_camera(dt);
        // A click, not a drag that orbited.
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsItemDeactivated() && io.MouseReleased[ImGuiMouseButton_Left] &&
            io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < 16) {
            pick_in_viewport({io.MousePos.x - from.x, io.MousePos.y - from.y}, {size.x, size.y});
        }

        const float aspect = static_cast<float>(width) / static_cast<float>(height);
        scene.advance_sun(dt);
        scene.update(renderer_, time * 1000);
        const auto* shadows = scene.shadow_frame(aspect, height, dt);
        const auto params = scene.frame(aspect);
        const auto picture = renderer_.draw_to_view(0, params, scene.visible(aspect), width, height, shadows);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (picture) {
            draw->AddImage(ImTextureRef(static_cast<ImTextureID>(*picture)), from, to);
        } else if (picture.error().message != view_error_) {
            view_error_ = picture.error().message;
            log_.add("viewport: " + view_error_);
        }
        view_->draw_overlay(*draw, {from.x, from.y}, {size.x, size.y});
        const float pad = ImGui::GetStyle().ItemSpacing.x;
        std::string text = view_path_;
        if (view_path_.empty()) {
            text = "Nothing open. File > Open map, or double-click a map in the asset browser.";
        } else if (!view_->loaded()) {
            text += "  (loading)";
        }
        draw->AddText(ImVec2(from.x + pad, from.y + pad), IM_COL32(230, 230, 230, 220), text.c_str());
    }
    ImGui::End();
}

void EditorApp::pick_in_viewport(Vec2 at, Vec2 size) {
    editor::MapDocument* d = view_ ? view_->document() : nullptr;
    if (!d) {
        return;
    }
    const bool toggle = ImGui::GetIO().KeyCtrl;
    const auto hits = view_->pick(at, size);
    if (hits.empty()) {
        if (!toggle) {
            d->selection().clear();
        }
        last_pick_ = {-1, -1};
        return;
    }
    // Again at the same place: the next one under it.
    std::size_t next = 0;
    if (!toggle && std::abs(at.x - last_pick_.x) < 4 && std::abs(at.y - last_pick_.y) < 4) {
        for (std::size_t i = 0; i < hits.size(); ++i) {
            if (hits[i].id == d->selection().primary()) {
                next = (i + 1) % hits.size();
            }
        }
    }
    last_pick_ = at;
    select(hits[next].id, toggle);
}

// Left drag (also with Alt): orbit. Middle drag: pan. Wheel: zoom. Right drag: look around, and
// WASD flies, Q and E down and up, Shift faster.
void EditorApp::control_camera(float dt) {
    const ImGuiIO& io = ImGui::GetIO();
    viewer::Scene& scene = view_->scene();
    render::OrbitCamera& camera = scene.camera;
    if (ImGui::IsItemActive()) { // a button went down here and is still held
        if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
            camera.look(io.MouseDelta.x, io.MouseDelta.y);
            // At the pace of what is looked at, and never so slow that a close-up cannot leave.
            const float pace =
                std::max(camera.distance, scene.zoom_min * 4) * dt * (io.KeyShift ? 2.5f : 0.8f);
            camera.fly(axis(ImGuiKey_D, ImGuiKey_A) * pace, axis(ImGuiKey_W, ImGuiKey_S) * pace,
                       axis(ImGuiKey_E, ImGuiKey_Q) * pace);
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
            camera.drag_pan(io.MouseDelta.x, io.MouseDelta.y);
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
                   io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] >= 16) {
            camera.drag_orbit(io.MouseDelta.x, io.MouseDelta.y);
        }
    }
    if (ImGui::IsItemHovered() && io.MouseWheel != 0) {
        camera.zoom(io.MouseWheel, scene.zoom_min, scene.zoom_max);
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
    ui_mark("menu.new_mod");
    if (ImGui::MenuItem("Open mod...")) {
        show_dialog(false);
    }
    ui_mark("menu.open_mod");
    const bool recent_open = ImGui::BeginMenu("Recent mods", !preferences_.recent_mods.empty());
    ui_mark("menu.recent");
    if (recent_open) {
        const std::vector<std::string> recent = preferences_.recent_mods; // opening reorders it
        for (std::size_t i = 0; i < recent.size(); ++i) {
            const std::string& folder = recent[i];
            const bool chosen = ImGui::MenuItem(folder.c_str());
            ui_mark("menu.recent." + std::to_string(i));
            if (chosen) {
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
    ui_mark("menu.close_mod");
}

void EditorApp::map_menu() {
    const bool listed = workspace_ && workspace_->index;
    const bool open = ImGui::BeginMenu("Open map", listed);
    ui_mark("menu.open_map");
    if (open) {
        const std::vector<std::string> paths = map_paths();
        for (const std::string& path : paths) {
            if (ImGui::MenuItem(path.c_str(), nullptr, path == view_path_)) {
                open_map(path);
            }
            ui_mark("menu.map." + path);
        }
        if (paths.empty()) {
            ImGui::TextDisabled("No maps.");
        }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Close map", nullptr, false, view_ && view_->document())) {
        open_map("");
    }
}

void EditorApp::layer_menu() {
    if (!ImGui::BeginMenu("Layers", view_ && view_->document())) {
        return;
    }
    for (std::size_t i = 0; i < editor::kMapLayers; ++i) {
        const auto layer = static_cast<editor::MapLayer>(i);
        if (view_->document()->count(layer) == 0) {
            continue;
        }
        bool shown = view_->shown(layer);
        if (ImGui::Checkbox(editor::layer_name(layer), &shown)) {
            view_->set_shown(layer, shown);
        }
    }
    ImGui::EndMenu();
}

// Everything placed, in groups; only the rows in view are made.
void EditorApp::map_outliner(editor::MapDocument& document) {
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##search", "Search name, prototype or id", outliner_query_.data(),
                                 outliner_query_.size())) {
        outliner_dirty_ = true;
    }
    ui_mark("outliner.search");
    // A selection made elsewhere is opened and scrolled to.
    const editor::ElementId primary = document.selection().primary();
    const bool follow = primary != outliner_shows_;
    outliner_shows_ = primary;
    const editor::MapElement* selected = follow ? document.find(primary) : nullptr;
    if (selected && outliner_query_[0]) {
        // A search that would hide it is dropped.
        const auto index = static_cast<std::uint32_t>(selected - document.elements().data());
        if (std::find(outliner_found_.begin(), outliner_found_.end(), index) == outliner_found_.end()) {
            outliner_query_[0] = 0;
            outliner_dirty_ = true;
        }
    }
    const bool searching = outliner_query_[0] != 0;
    if (selected && !outliner_open_[static_cast<std::size_t>(selected->layer)]) {
        outliner_open_[static_cast<std::size_t>(selected->layer)] = true;
        outliner_dirty_ = true;
    }

    if (std::exchange(outliner_dirty_, false)) {
        document.search(outliner_query_.data(), outliner_found_);
        std::array<std::size_t, editor::kMapLayers> matches{};
        for (const std::uint32_t i : outliner_found_) {
            ++matches[static_cast<std::size_t>(document.elements()[i].layer)];
        }
        outliner_rows_.clear();
        std::size_t at = 0; // outliner_found_ is in the order of the layers
        for (std::size_t l = 0; l < editor::kMapLayers; ++l) {
            if (matches[l] == 0) {
                continue;
            }
            const auto layer = static_cast<editor::MapLayer>(l);
            outliner_rows_.push_back({layer, -1});
            if (searching || outliner_open_[l]) {
                for (std::size_t i = 0; i < matches[l]; ++i) {
                    outliner_rows_.push_back({layer, static_cast<std::int32_t>(outliner_found_[at + i])});
                }
            }
            at += matches[l];
        }
    }

    ImGui::TextDisabled("%zu of %zu", outliner_found_.size(), document.elements().size());
    ImGui::BeginChild("rows");
    int target = -1;
    if (selected) {
        const auto index = static_cast<std::int32_t>(selected - document.elements().data());
        for (std::size_t i = 0; i < outliner_rows_.size(); ++i) {
            if (outliner_rows_[i].element == index) {
                target = static_cast<int>(i);
            }
        }
    }
    const float height = ImGui::GetFrameHeight();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(outliner_rows_.size()), height + ImGui::GetStyle().ItemSpacing.y);
    if (target >= 0) {
        clipper.IncludeItemByIndex(target);
    }
    bool rows_change = false;
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const OutlinerRow r = outliner_rows_[static_cast<std::size_t>(row)];
            const auto l = static_cast<std::size_t>(r.layer);
            ImGui::PushID(row);
            if (r.element < 0) {
                const bool open = searching || outliner_open_[l];
                if (ImGui::ArrowButton("open", open ? ImGuiDir_Down : ImGuiDir_Right) && !searching) {
                    outliner_open_[l] = !outliner_open_[l];
                    rows_change = true;
                }
                ui_mark(std::string("outliner.layer.") + editor::layer_name(r.layer));
                ImGui::SameLine();
                bool shown = view_->shown(r.layer);
                if (ImGui::Checkbox("##shown", &shown)) {
                    view_->set_shown(r.layer, shown);
                }
                ui_mark(std::string("outliner.shown.") + editor::layer_name(r.layer));
                ImGui::SetItemTooltip(
                    r.layer == editor::MapLayer::Liquids ? "Outlines and picking; water is always drawn"
                    : r.layer == editor::MapLayer::Decals || r.layer == editor::MapLayer::DetailPolygons
                        ? "Decals and detail polygons are shown together"
                        : "Show in the viewport");
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%s (%zu)", editor::layer_name(r.layer), document.count(r.layer));
            } else {
                const editor::MapElement& e = document.elements()[static_cast<std::size_t>(r.element)];
                ImGui::Indent();
                ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0, 0.5f));
                if (ImGui::Selectable(e.label.c_str(), document.selection().contains(e.id),
                                      ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0, height))) {
                    select(e.id, ImGui::GetIO().KeyCtrl);
                    outliner_shows_ = document.selection().primary(); // already in view
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        view_->frame_element(e.id);
                    }
                }
                ImGui::PopStyleVar();
                ui_mark("outliner.row." + std::to_string(row));
                if (e.id == document.selection().primary()) {
                    ui_mark("outliner.selected");
                }
                ImGui::SetItemTooltip("%s\n#%u", e.source.c_str(), e.legacy_id);
                ImGui::Unindent();
            }
            if (row == target) {
                ImGui::SetScrollHereY();
            }
            ImGui::PopID();
        }
    }
    outliner_dirty_ = outliner_dirty_ || rows_change;
    ImGui::EndChild();
}

void EditorApp::map_inspector(editor::MapDocument& document) {
    const editor::ElementId primary = document.selection().primary();
    const editor::MapElement* element = document.find(primary);
    if (!element) {
        ImGui::TextDisabled("Nothing selected.");
        return;
    }
    if (document.selection().size() > 1) {
        ImGui::TextDisabled("%zu selected; the last one:", document.selection().size());
    }
    ImGui::TextWrapped("%s", element->label.c_str());
    if (ImGui::Button("Frame")) {
        view_->frame_element(primary);
    }
    if (ImGui::BeginTable("properties", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
        for (const editor::MapProperty& p : document.properties(primary)) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", p.name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", p.value.c_str());
        }
        ImGui::EndTable();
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
    ui_mark("dialog.folder");
    ImGui::SameLine();
    if (ImGui::Button("Browse...")) {
        if (scripted_folder_.empty()) {
            renderer_.choose_folder(folder_edit_.data());
        } else {
            std::snprintf(folder_edit_.data(), folder_edit_.size(), "%s", scripted_folder_.c_str());
        }
    }
    ui_mark("dialog.browse");
    if (create) {
        ImGui::InputText("Id", id_edit_.data(), id_edit_.size());
        ui_mark("dialog.id");
        ImGui::SetItemTooltip("Letters, digits and '_'");
        ImGui::InputText("Name", mod_name_edit_.data(), mod_name_edit_.size());
        ui_mark("dialog.name");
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
    ui_mark("dialog.ok");
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel");
    ui_mark("dialog.cancel");
    if (cancel || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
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
        if (editor::MapDocument* map = view_ ? view_->document() : nullptr) {
            map_outliner(*map);
        } else if (editor::TestDocument* d = editable()) {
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
            ImGui::TextDisabled("No map open.\nFile > Open map lists what is placed on one here.");
        }
    }
    ImGui::End();
}

void EditorApp::inspector_panel() {
    if (!preferences_.show_inspector) {
        return;
    }
    if (ImGui::Begin(kInspector, &preferences_.show_inspector)) {
        editor::MapDocument* map = view_ ? view_->document() : nullptr;
        if (map) {
            map_inspector(*map);
        }
        editor::TestDocument* d = map ? nullptr : editable();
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
        } else if (!map) {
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
        } else if (view_ && view_->document()) {
            ImGui::TextDisabled("A legacy map is only looked at:\nthere is nothing to undo.");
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
        const bool recover = ImGui::Button("Recover");
        ui_mark("recovery.recover");
        if (recover) {
            log_.add(document_->recover());
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        const bool discard = ImGui::Button("Discard");
        ui_mark("recovery.discard");
        if (discard) {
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
        const bool keep = ImGui::Button("Save");
        ui_mark("unsaved.save");
        if (keep) {
            go_on = save();
            done = true;
        }
        ImGui::SameLine();
        const bool drop = ImGui::Button("Don't save");
        ui_mark("unsaved.dont_save");
        if (drop) {
            document_->discard_changes();
            go_on = done = true;
        }
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Cancel");
        ui_mark("unsaved.cancel");
        if (cancel || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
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
