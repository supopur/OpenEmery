#include "editor_app.hpp"

#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/editor/map_files.hpp"
#include "oe/editor/rename_asset.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"
#include "imgui_internal.h" // the dock builder

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>
#include <utility>

namespace oe::editor_app {
namespace {

std::filesystem::path to_path(std::string_view utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string s = path.u8string();
    return std::string(s.begin(), s.end());
}

} // namespace

EditorApp::EditorApp(drivers::Renderer& renderer, editor::Preferences& preferences, Log& log,
                     WorkspaceSetup setup)
    : renderer_(renderer), preferences_(preferences), log_(log), setup_(std::move(setup)) {
    apply_theme(ImGui::GetStyle().FontScaleDpi);
    browser_.set_folder_mode(preferences_.asset_folders);
    browser_.set_kinds(preferences_.asset_kinds);
    browser_.set_icon_size(preferences_.asset_icon);
    browser_.set_from(static_cast<editor::AssetFrom>(preferences_.asset_from));
    browser_.set_folder(preferences_.asset_folder);
    tool_settings_.tool = static_cast<editor::Tool>(preferences_.tool);
    tool_settings_.local = preferences_.tool_local;
    tool_settings_.snap = preferences_.tool_snap;
    tool_settings_.follow = preferences_.tool_follow;
    tool_settings_.grid = preferences_.tool_grid;
    tool_settings_.grid_m = preferences_.grid_m;
    tool_settings_.angle_degrees = preferences_.angle_degrees;
}

std::string EditorApp::open_mod(const std::filesystem::path& folder, std::string map) {
    auto project = editor::Project::open(folder, setup_.cache_root);
    if (!project) {
        return project.error().message;
    }
    ask_before([this, opened = std::make_shared<std::unique_ptr<editor::Project>>(std::move(*project)),
                map = std::move(map)] {
        if (!map.empty()) {
            view_path_ = map;
            view_is_map_ = true;
        }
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
    new_dialog_.close();
    edit_new_.clear();
    tools_.reset();
    lights_.reset();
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

void EditorApp::reimport_model(const std::string& path) {
    reimport_ = path;
    reimport_waits_ = false;
}

// Between frames: the view and the light editor, which holds it, are both made again.
void EditorApp::reimport_pending() {
    if (reimport_.empty() || !workspace_) {
        return;
    }
    const bool shown = view_ && !view_path_.empty() && !view_is_map_;
    if (shown && ((lights_ && (lights_->dirty() || lights_->modal())) || pending_recovery())) {
        if (!std::exchange(reimport_waits_, true)) {
            log_.add(reimport_ + " changed: save to reimport it");
        }
        return;
    }
    const std::string path = std::exchange(reimport_, {});
    if (!shown) {
        if (!view_) {
            workspace_->remount(renderer_);
        }
        return;
    }
    // A file that is half written or broken leaves the old picture.
    {
        workspace_->remount(renderer_); // a new buffer or texture file; nothing is reading now
        assets::AssetLoader probe(workspace_->files, 1);
        if (!probe.model(path)) {
            for (const auto& warning : probe.warnings()) {
                log_.add("reimport: " + warning);
            }
            return;
        }
    }
    const bool editing = lights_ != nullptr;
    const bool vehicle = editing && lights_->vehicle();
    const render::Camera camera = view_->scene().camera;
    show_pending_ = true;
    load_view();
    if (!view_ || view_path_.empty()) {
        return;
    }
    view_->scene().camera = camera;
    camera_pending_ = false;
    if (editing) {
        edit_lights();
        if (lights_) {
            lights_->vehicle_mode(vehicle);
        }
    }
    log_.add("Reimported " + path);
}

void EditorApp::poll_gltf_reimport(double time) {
    if (time - gltf_poll_time_ < 0.5 || !workspace_ || !workspace_->project || view_path_.empty() || view_is_map_) {
        return;
    }
    gltf_poll_time_ = time;
    std::string model_path;
    const std::string folded_view = vfs::fold_case(view_path_);
    if (folded_view.ends_with(".glb") || folded_view.ends_with(".gltf")) {
        model_path = view_path_;
    } else if (lights_) {
        if (const auto* node = lights_->doc().definition().tree.root.child("Prototype")) {
            if (const auto m = node->get_string("ModelName"); m && !m->empty()) {
                const std::string fm = vfs::fold_case(*m);
                if (fm.ends_with(".glb") || fm.ends_with(".gltf")) {
                    model_path = *m;
                }
            }
        }
    }
    if (model_path.empty()) {
        gltf_watched_path_.clear();
        return;
    }
    const vfs::ParsedPath parsed = vfs::parse(model_path);
    if (parsed.device == "base") {
        gltf_watched_path_.clear();
        return;
    }
    const auto disk = workspace_->project->folder() /
                      std::filesystem::path(std::u8string(parsed.path.begin(), parsed.path.end()));
    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(disk, ec);
    if (ec) {
        return;
    }
    std::filesystem::path settings_disk = disk;
    settings_disk.replace_extension(".import.toml");
    std::error_code sec;
    const auto smtime = std::filesystem::last_write_time(settings_disk, sec);
    const auto effective_smtime = sec ? std::filesystem::file_time_type{} : smtime;
    if (gltf_watched_path_ != model_path) {
        gltf_watched_path_ = model_path;
        gltf_watched_mtime_ = mtime;
        gltf_settings_mtime_ = effective_smtime;
        return;
    }
    if (mtime != gltf_watched_mtime_ || effective_smtime != gltf_settings_mtime_) {
        gltf_watched_mtime_ = mtime;
        gltf_settings_mtime_ = effective_smtime;
        reimport_model(model_path);
    }
}

void EditorApp::show(const std::string& path, bool map) {
    ask_before_map([this, path, map] {
        remember_session(); // the camera of what is left
        view_path_ = path;
        view_is_map_ = map;
        show_pending_ = true;
        if (!in_frame_) {
            load_view();
        }
    });
}

std::optional<Vec3> EditorApp::selected_position() const {
    if (const auto* d = current_markers(); d && !d->selected.empty()) return d->pivot();
    if (lights_) {
        return lights_->position();
    }
    const editor::MapDocument* d = view_ ? view_->document() : nullptr;
    const editor::MapElement* e = d ? d->find(d->selection().primary()) : nullptr;
    return e ? std::optional(e->position) : std::nullopt;
}

bool EditorApp::map_edited() const {
    const editor::CommandStack* history = view_ ? view_->history() : nullptr;
    return history && history->dirty();
}

std::size_t EditorApp::object_count() const {
    std::size_t n = 0;
    if (const editor::MapDocument* d = view_ ? view_->document() : nullptr) {
        for (std::size_t i = 0; i < editor::kMapLayers; ++i) {
            const auto layer = static_cast<editor::MapLayer>(i);
            n += editor::is_object_layer(layer) ? d->count(layer) : 0;
        }
    }
    return n;
}

void EditorApp::ask_before_map(std::function<void()> then) {
    if (auto* d = marker_draft(true); d && d->list != d->saved) {
        after_markers_ = std::move(then);
    } else if (map_edited()) {
        ask_map_ = true;
        after_map_ = std::move(then);
    } else if (lights_ && lights_->dirty() && !pending_recovery()) {
        ask_lights_ = true;
        after_lights_ = std::move(then);
    } else {
        then();
    }
}

void EditorApp::load_view() {
    if (!workspace_ || !std::exchange(show_pending_, false)) {
        return;
    }
    const auto fresh = [&] {
        picture_source_ = {};
        picture_loaded_.reset();
        picture_refresh_ = false;
        picture_message_.clear();
        tools_.reset();
        lights_.reset();
        view_.reset();
        renderer_.release_scene();
        if (std::exchange(files_stale_, false)) {
            workspace_->remount(renderer_);
        }
        std::filesystem::path spill; // where old undo steps go when memory is full
        if (!setup_.cache_root.empty()) {
            spill = setup_.cache_root / ("undo-" + editor::to_string(editor::make_element_id()) + ".tmp");
        }
        view_ = std::make_unique<MapView>(renderer_, workspace_->files, std::move(spill), setup_.graphics);
        controls_.reset();
        renderer_.capture_mouse(false);
    };
    fresh();
    // Marker files are read again: they may have changed since. Unsaved drafts stay.
    std::erase_if(marker_drafts_, [](const auto& entry) { return entry.second.list == entry.second.saved; });
    if (auto* d = marker_draft(true)) {
        d->finish(false);
        d->selected.clear();
        d->active = d->pressed = d->placing = false;
        d->box.reset();
    }
    outliner_dirty_ = true;
    outliner_shows_ = {};
    text_field_ = 0;
    prototype_commands_.clear();
    outliner_open_.fill(false);
    if (view_path_.empty()) {
        return;
    }
    camera_pending_ = remember_ && !preferences_.camera(view_path_).empty();
    Result<void> r;
    if (view_is_map_ && editor::is_native_map(view_path_)) {
        const std::filesystem::path folder = native_map_folder(view_path_);
        if (folder.empty()) {
            r = make_error("not found");
        } else {
            std::optional<editor::OpenDocument::Options> options;
            const editor::Project* p = workspace_->project.get();
            if (p && map_write_refusal().empty() && *folder.lexically_relative(p->folder()).begin() != "..") {
                options = map_options(folder);
            }
            r = view_->open_native(view_path_, folder, std::move(options));
        }
    } else {
        r = view_is_map_ ? view_->open_map(view_path_) : view_->show_model(view_path_);
    }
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

std::filesystem::path EditorApp::native_map_folder(const std::string& path) const {
    const bool base = path.starts_with("base:");
    const std::size_t colon = path.find(':');
    const std::string relative = colon == std::string::npos ? path : path.substr(colon + 1);
    std::vector<std::filesystem::path> roots; // the one on top first
    if (!base) {
        if (const editor::Project* p = workspace_ ? workspace_->project.get() : nullptr) {
            roots.push_back(p->folder());
        }
        roots.insert(roots.end(), setup_.below.rbegin(), setup_.below.rend());
    }
    roots.push_back(setup_.base);
    for (const auto& root : roots) {
        if (root.empty()) {
            continue;
        }
        const std::filesystem::path file = editor::file_in_folder(root, relative);
        std::error_code error;
        // A save that was cut short may have left only its list and the new files.
        if (!file.empty() && (std::filesystem::exists(file, error) ||
                              std::filesystem::exists(file.parent_path() / ".oesave", error))) {
            return file.parent_path();
        }
    }
    return {};
}

std::string EditorApp::map_write_refusal() const {
    const editor::Project* p = workspace_ ? workspace_->project.get() : nullptr;
    if (!p) {
        return "Open a mod to save maps: nothing is written into the game's folder.";
    }
    if (p->read_only()) {
        return p->note();
    }
    if (p->legacy()) {
        if (p->state_folder().empty() && setup_.cache_root.empty()) {
            return "There is no cache folder to keep recovery data in.";
        }
    }
    return {};
}

editor::OpenDocument::Options EditorApp::map_options(const std::filesystem::path& folder) const {
    const editor::Project& p = *workspace_->project;
    editor::OpenDocument::Options options;
    options.state_folder = p.state_folder().empty() ? setup_.cache_root / "maps" : p.state_folder();
    options.state_name = folder.lexically_relative(p.folder());
    return options;
}

std::string EditorApp::imported_map_folder() const {
    const std::size_t colon = view_path_.find(':');
    std::string name = colon == std::string::npos ? view_path_ : view_path_.substr(colon + 1);
    if (name.ends_with(".e4m") || name.ends_with(".E4M")) {
        name.resize(name.size() - 4);
    }
    return name.find('/') == std::string::npos ? "Maps/" + name : name;
}

std::string EditorApp::map_save_refusal() const {
    if (!view_ || !view_->document() || view_->file()) {
        return {};
    }
    if (std::string refusal = map_write_refusal(); !refusal.empty()) {
        return refusal;
    }
    if (editor::is_native_map(view_path_)) {
        return "This map belongs to another mod or the game: it cannot be saved from here.";
    }
    const std::filesystem::path file =
        editor::file_in_folder(workspace_->project->folder(), imported_map_folder() + "/map.toml");
    std::error_code error;
    if (file.empty()) {
        return "The map has no name to save it under.";
    }
    if (std::filesystem::exists(file.parent_path(), error) &&
        !std::filesystem::is_empty(file.parent_path(), error)) {
        return imported_map_folder() + "/ is there already: open " + imported_map_folder() + "/map.toml.";
    }
    return {};
}

bool EditorApp::save_map() {
    if (!view_ || !view_->document() || !view_->loaded()) {
        return false;
    }
    if (editor::OpenDocument* file = view_->file()) {
        if (auto r = file->save(); !r) {
            log_.add("save: " + r.error().message);
            return false;
        }
        log_.add("saved " + view_path_);
        return true;
    }
    if (const std::string refusal = map_save_refusal(); !refusal.empty()) {
        log_.add("save: " + refusal);
        return false;
    }
    const std::string relative = imported_map_folder() + "/map.toml";
    const std::filesystem::path folder =
        editor::file_in_folder(workspace_->project->folder(), relative).parent_path();
    if (auto r = view_->save_as(relative, folder, map_options(folder)); !r) {
        log_.add("save: " + r.error().message);
        return false;
    }
    view_path_ = relative;
    files_stale_ = true; // the asset list is read again with the next view
    log_.add("saved as " + view_path_);
    return true;
}

void EditorApp::rename_popup() {
    constexpr const char* kTitle = "Rename";
    if (rename_asset_.empty() || rename_now_) {
        return;
    }
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(24 * em, 0));
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize)) {
        return;
    }
    ImGui::TextWrapped("%s", rename_asset_.c_str());
    ImGui::SetNextItemWidth(-1);
    const bool entered = ImGui::InputText("##name", rename_edit_.data(), rename_edit_.size(),
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    ui_mark("rename.name");
    if (rename_left_ > 0) {
        ImGui::TextDisabled("%zu old files keep the old name", rename_left_);
        help("Prototypes, maps and scripts in the original formats are not rewritten.");
    }
    const bool unsaved = map_edited() || markers_dirty() || (lights_ && lights_->dirty());
    if (unsaved) {
        ImGui::TextDisabled("Save first");
        help("What is open has unsaved changes.");
    }
    const int pressed = dialog_footer("Rename", !unsaved && rename_edit_[0], "rename.ok", "rename.cancel");
    const bool yes = pressed > 0 || (entered && !unsaved && rename_edit_[0]);
    if (yes) {
        rename_now_ = true;
    } else if (pressed < 0) {
        rename_asset_.clear();
    }
    if (yes || rename_asset_.empty()) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void EditorApp::rename_pending() {
    if (!std::exchange(rename_now_, false)) {
        return;
    }
    const std::string path = std::exchange(rename_asset_, {});
    const editor::Project* p = workspace_ ? workspace_->project.get() : nullptr;
    if (!p || p->read_only() || !workspace_->index) {
        return;
    }
    // Nothing may hold the files: the view reads them, and its map may name the asset.
    tools_.reset();
    lights_.reset();
    view_.reset();
    renderer_.release_scene();
    const editor::AssetIndex& index = *workspace_->index;
    const auto renamed = editor::rename_asset(p->folder(), index, index.find(path), rename_edit_.data());
    if (!renamed) {
        log_.add("rename: " + renamed.error().message);
    } else {
        log_.add("renamed " + path + " to " + renamed->path + ", " + std::to_string(renamed->maps) +
                 " maps updated");
        if (!view_is_map_ && vfs::fold_case(view_path_) == vfs::fold_case(path)) {
            view_path_ = renamed->path;
        }
        browser_.select(renamed->path);
        files_stale_ = true;
    }
    show_pending_ = true;
}

void EditorApp::map_save_popup() {
    constexpr const char* kTitle = "New mod folder?";
    if (!ask_new_map_) {
        return;
    }
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s/", imported_map_folder().c_str());
        help("New in this legacy mod folder, in OpenEmery's own format. The original game does not read it.");
        const int pressed = dialog_footer("Save", true, "legacy.save", "legacy.cancel");
        if (pressed > 0) {
            save_map();
        }
        if (pressed != 0) {
            ask_new_map_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

std::string EditorApp::project_folder() const {
    const editor::Project* p = workspace_ ? workspace_->project.get() : nullptr;
    return p ? to_utf8(p->folder()) : std::string();
}

std::string EditorApp::selected_name() const {
    if (const auto* d = current_markers(); d && !d->selected.empty()) return d->list[d->selected.back()].name;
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
    // Native maps of the mod are read from the folder itself, so that one just saved is there.
    std::unordered_set<std::string> seen;
    if (const editor::Project* p = workspace_->project.get()) {
        std::error_code error;
        using Iterator = std::filesystem::recursive_directory_iterator;
        const std::filesystem::path maps = editor::file_in_folder(p->folder(), "Maps");
        for (Iterator it(maps, error); !error && it != Iterator(); it.increment(error)) {
            std::error_code ignored;
            if (it->is_directory(ignored) &&
                std::filesystem::is_regular_file(it->path() / "map.toml", ignored)) {
                out.push_back(to_utf8(it->path().lexically_relative(p->folder()) / "map.toml"));
                std::replace(out.back().begin(), out.back().end(), '\\', '/');
                seen.insert(vfs::fold_case(out.back()));
                it.disable_recursion_pending();
            }
        }
        std::sort(out.begin(), out.end());
    }
    for (const bool mod : {true, false}) { // the mod's own first
        for (const editor::Asset& a : workspace_->index->assets()) {
            if (a.kind == model::AssetKind::Map && a.mod == mod &&
                !seen.contains(vfs::fold_case(editor::asset_vfs_path(a)))) {
                out.push_back(editor::asset_vfs_path(a));
            }
        }
    }
    return out;
}

bool EditorApp::assets_listed() const {
    return workspace_ && workspace_->index;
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
    view_->sync();
    gliding([&] { view_->frame_element(id); });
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
    ask_before_map([this, then = std::move(then)] {
        if (document_ && document_->dirty() && !document_->recovery_available()) {
            ask_unsaved_ = true;
            after_ask_ = then;
        } else {
            then();
        }
    });
}

void EditorApp::frame(double time, float dt) {
    // Before anything is shown: another mod, model or map, and pictures that are let go.
    switch_workspace();
    rename_pending();
    load_view();
    edit_new_prototype();
    reimport_pending();
    if (std::exchange(close_lights_, false)) {
        if (lights_) {
            lights_->restore_model();
        }
        lights_.reset();
    }
    in_frame_ = true;
    if (workspace_) {
        if (workspace_->refresh() && workspace_->scan->done() && !workspace_->roots.empty()) {
            char line[160];
            std::snprintf(line, sizeof line, "assets: %zu, read in %.1f s (listed in %.1f s)",
                          workspace_->index->size(), workspace_->scan->total_seconds(),
                          workspace_->scan->list_seconds());
            log_.note(line);
            std::size_t broken = 0;
            for (const editor::Asset& a : workspace_->index->assets()) {
                if (a.broken && ++broken <= 20) {
                    log_.note(std::string(a.mod ? "mod " : "game ") + a.path +
                             " cannot be read: " + a.problem);
                }
            }
            if (broken > 20) {
                log_.note(std::to_string(broken - 20) + " more files cannot be read");
            }
        }
        workspace_->thumbnails->new_frame();
    }
    if (dialog_ != Dialog::None) { // else the "New prototype" window's, if it asked
        if (auto chosen = renderer_.take_chosen_folder()) {
            std::snprintf(folder_edit_.data(), folder_edit_.size(), "%s", chosen->c_str());
        }
    }
    // A map's tools come once it has loaded.
    if (!tools_ && view_ && view_->document() && view_->loaded()) {
        tools_ = std::make_unique<MapTools>(*view_, tool_settings_, log_);
    }
    const bool asking = after_markers_ || ask_unsaved_ || ask_map_ || ask_new_map_ || !rename_asset_.empty() || ask_lights_ ||
                        ask_legacy_save_ || palette_open_ || package_.is_open() || dialog_ != Dialog::None ||
                        pending_recovery() != nullptr;
    const bool typing = ImGui::GetIO().WantTextInput;
    const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    // A running G, R or S has the keyboard.
    auto* markers = marker_draft();
    if (markers && !view_is_map_ && !lights_->marker_selected() && markers->active) {
        markers->finish(false);
        markers->active = false;
        markers->selected.clear();
    }
    const bool transforming = (markers && (markers->drag || markers->modal)) || (tools_ && tools_->modal()) || (lights_ && lights_->modal());
    const bool flying = controls_.flying(); // the letters are its own
    for (const auto& b : kModernKeys) {
        if (asking || popup || transforming || flying || b.chord == 0) {
            continue;
        }
        // A text field keeps its own editing keys.
        const bool app_wide =
            b.action == Action::Save || b.action == Action::Quit || b.action == Action::ResetLayout;
        if (!app_wide && typing) {
            continue;
        }
        // Escape is the map tools' own; while measuring, Backspace takes a point back.
        if ((b.action == Action::Deselect && !lights_ && !(markers && markers->active) && b.chord == ImGuiKey_Escape) ||
            (b.chord == ImGuiKey_Backspace && tool_settings_.measuring)) {
            continue;
        }
        // While placing, R turns the ghost.
        if (b.action == Action::ModalRotate && tools_ && tools_->placing()) {
            continue;
        }
        const bool repeats = b.action == Action::Undo || b.action == Action::Redo ||
                             b.action == Action::PreviousObject || b.action == Action::NextObject;
        const ImGuiInputFlags flags = ImGuiInputFlags_RouteGlobal | (repeats ? ImGuiInputFlags_Repeat : 0);
        const ImGuiKeyChord row = preferences_.emulate_numpad ? emulated_numpad(b.chord) : 0;
        if (ImGui::Shortcut(b.chord, flags) || (row != 0 && ImGui::Shortcut(row, flags))) {
            run(b.action);
        }
    }
    if (tools_ && !(markers && markers->active) && !asking && !popup && !typing && !flying) {
        tools_->keys(dt);
    }
    restore_camera();
    menu_bar(); // before the dock space, which fills what the bar leaves
    dock_space();
    if (bake_job_.valid() && bake_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        bake_report_ = bake_job_.get();
        show_problems_ = true;
        log_.add("Bake finished with " + std::to_string(bake_report_.errors.size()) + " errors and " +
                 std::to_string(bake_report_.warnings.size()) + " warnings");
    }
    if (show_problems_) {
        ImGui::SetNextWindowSize({540, 300}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Problems", &show_problems_)) {
            const auto root = bake_root_.generic_u8string();
            ImGui::TextWrapped("%s", std::string(root.begin(), root.end()).c_str());
            if (bake_job_.valid()) {
                ImGui::TextUnformatted("Baking saved project files...");
            } else if (bake_root_.empty()) {
                ImGui::TextUnformatted("Use File > Bake saved project to check the project.");
            } else {
                ImGui::Text("%zu written, %zu unchanged, %zu blocks reused", bake_report_.written,
                            bake_report_.unchanged, bake_report_.reused_blocks);
                ImGui::Text("%zu errors, %zu warnings", bake_report_.errors.size(), bake_report_.warnings.size());
                ImGui::Separator();
                for (const auto& error : bake_report_.errors) {
                    ImGui::TextWrapped("Error: %s", error.c_str());
                }
                for (const auto& warning : bake_report_.warnings) {
                    ImGui::TextWrapped("Warning: %s", warning.c_str());
                }
            }
        }
        ImGui::End();
    }
    viewport_panel(time, dt);
    outliner_panel();
    if (markers && markers->active) {
        if ((view_->document() && !view_->document()->selection().empty()) ||
            (lights_ && !lights_->marker_selected())) {
            markers->finish();
            markers->active = false;
            markers->selected.clear();
        }
    }
    properties_window();
    asset_panel();
    log_panel();
    sequencer_panel();
    if (focus_assets_ > 0 && --focus_assets_ == 0 && preferences_.show_assets) {
        ImGui::SetWindowFocus(window_name("Asset browser").c_str());
    }
    mod_dialog();
    if (const auto wanted = browser_.take_new()) {
        new_prototype(*wanted);
    }
    new_prototype_popup();
    if (time - camera_kept_ > 1 || time < camera_kept_) { // not each frame: every change is written
        camera_kept_ = time;
        remember_session();
    }
    if (const std::string map = browser_.take_open_map(); !map.empty()) {
        open_map(map);
    }
    browser_.place_on_double_click(tools_ != nullptr);
    if (const std::string prototype = browser_.take_place(); !prototype.empty() && tools_) {
        tools_->place(prototype);
    }
    if (const std::string path = browser_.take_rename(); !path.empty() && workspace_ && workspace_->index) {
        const editor::AssetIndex& index = *workspace_->index;
        if (const std::size_t at = index.find(path); at < index.size()) {
            rename_asset_ = path;
            const std::string_view name = index.assets()[at].name();
            std::snprintf(rename_edit_.data(), rename_edit_.size(), "%.*s",
                          static_cast<int>(std::min(name.find_last_of('.'), name.size())), name.data());
            rename_left_ = editor::rename_leaves(index, at).size();
        }
    }
    // "Edit", from the browser or from an object of the map.
    std::string edited = browser_.take_edit();
    if (edited.empty() && tools_) {
        edited = tools_->take_edit();
    }
    if (!edited.empty()) {
        edit_new_ = edited; // "Edit" goes straight into editing it
        edit_new_lights_ = false;
        show_model(edited);
    }
    if (const std::string path = browser_.take_reimport(); !path.empty()) {
        reimport_model(path);
    }
    poll_gltf_reimport(time);
    about_popup();
    recovery_popup();
    unsaved_popup();
    marker_popup();
    map_popup();
    map_save_popup();
    rename_popup();
    lights_popups();
    palette_popup();
    package_.draw(renderer_, log_);
    if (editor::OpenDocument* file = lights_ ? lights_->file() : nullptr) {
        file->tick(time);
        for (const auto& problem : file->take_problems()) {
            log_.add(problem);
        }
    }
    if (editor::OpenDocument* file = view_ ? view_->file() : nullptr) {
        file->tick(time);
        for (const auto& problem : file->take_problems()) {
            log_.add(problem);
        }
    }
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
    pinch_ = 1;
    motion_ = {};

    const ImVec2 size = ImGui::GetIO().DisplaySize;
    if (size.x >= 1 && size.y >= 1) { // not while minimized
        preferences_.window_width = static_cast<std::uint32_t>(size.x);
        preferences_.window_height = static_cast<std::uint32_t>(size.y);
    }
}

std::string EditorApp::unsettled() const {
    if (workspace_ && !workspace_->roots.empty()) {
        if (!workspace_->scan->done() || !workspace_->index) return "the file list";
        if (!workspace_->thumbnails->idle()) return "pictures of the asset browser";
    }
    if (!view_loaded()) return "the view's files";
    if (!view_) return {};
    const render::ShadowStats& shadows = view_->scene().last_shadow_frame().stats;
    return shadows.missing_tiles != 0 ? "missing shadow tiles"
           : shadows.rebaking         ? "shadows being drawn again"
           : shadows.fading           ? "shadows fading in"
                                      : "";
}

bool EditorApp::view_settled() const {
    return unsettled().empty();
}

void EditorApp::run(Action action) {
    switch (action) {
    case Action::NewPrototype:
        new_prototype(NewPrefill{});
        break;
    case Action::Save:
        if (auto* d = marker_draft(true); d && d->list != d->saved) {
            save_markers(*d); // a bad marker is logged, and does not hold the document back
            if (!map_edited() && !(lights_ && lights_->dirty())) return;
        }
        if (!lights_ && view_ && view_->document()) {
            const editor::Project* p = workspace_->project.get();
            if (!view_->file() && p && p->legacy() && map_save_refusal().empty()) {
                ask_new_map_ = true;
            } else {
                save_map();
            }
        } else if (!lights_) {
            save();
        } else if (lights_->adds_to_legacy_mod()) {
            ask_legacy_save_ = true;
        } else {
            save_lights();
        }
        return;
    case Action::ResetLayout:
        reset_layout_ = true;
        return;
    case Action::Quit:
        request_quit();
        return;
    case Action::Palette:
        palette_open_ = true;
        palette_query_ = {};
        palette_row_ = 0;
        return;
    case Action::Place:
        start_placing_selected_asset();
        return;
    case Action::SidePanel:
        preferences_.show_inspector = !preferences_.show_inspector;
        return;
    case Action::MapProperties:
        sidebar_tab_ = preferences_.show_inspector && sidebar_tab_ == SidebarTab::Map ? SidebarTab::Object
                                                                                      : SidebarTab::Map;
        preferences_.show_inspector = true;
        return;
    case Action::ViewFront:
    case Action::ViewBack:
    case Action::ViewRight:
    case Action::ViewLeft:
    case Action::ViewTop:
    case Action::ViewBottom:
    case Action::ViewOpposite:
    case Action::ViewOrtho:
    case Action::OrbitLeft:
    case Action::OrbitRight:
    case Action::OrbitUp:
    case Action::OrbitDown:
    case Action::ZoomIn:
    case Action::ZoomOut:
    case Action::Fly:
        view_action(action);
        return;
    default:
        break;
    }
    if (view_ && (action == Action::FrameSelection || action == Action::FrameAll)) {
        gliding([&] { run_in_view(action); });
        return;
    }
    run_in_view(action);
}

void EditorApp::run_in_view(Action action) {
    if (marker_action(action)) return;
    if (lights_ && lights_->run(action)) {
        return;
    }
    if (tools_ && tools_->run(action)) {
        return;
    }
    switch (action) {
    case Action::Undo:
        if (!view_ || !view_->document()) {
            if (editable()) {
                document_->history().undo();
            }
        }
        break;
    case Action::Redo:
        if (!view_ || !view_->document()) {
            if (editable()) {
                document_->history().redo();
            }
        }
        break;
    case Action::Delete:
        if (!view_ || !view_->document()) {
            delete_selected();
        }
        break;
    case Action::FrameSelection: // nothing selected: everything
    case Action::FrameAll:
        if (view_ && !view_path_.empty()) {
            view_->frame_all();
        }
        break;
    default:
        break;
    }
}

void EditorApp::view_action(Action action) {
    if (!view_) {
        return;
    }
    render::Camera& camera = view_->scene().camera;
    const bool vehicle = !view_->document(); // a prototype is seen as itself, a map as the world
    constexpr float kStep = 0.2617994f;      // 15 degrees
    const auto side = [&](editor::ViewSide s) { controls_.look_from(camera, s, vehicle); };
    switch (action) {
    case Action::ViewFront:
        side(editor::ViewSide::Front);
        break;
    case Action::ViewBack:
        side(editor::ViewSide::Back);
        break;
    case Action::ViewRight:
        side(editor::ViewSide::Right);
        break;
    case Action::ViewLeft:
        side(editor::ViewSide::Left);
        break;
    case Action::ViewTop:
        side(editor::ViewSide::Top);
        break;
    case Action::ViewBottom:
        side(editor::ViewSide::Bottom);
        break;
    case Action::ViewOpposite:
        controls_.look_opposite(camera, vehicle);
        break;
    case Action::ViewOrtho:
        controls_.toggle_orthographic(camera);
        break;
    case Action::OrbitLeft:
        controls_.orbit_step(camera, kStep, 0, viewport_world());
        break;
    case Action::OrbitRight:
        controls_.orbit_step(camera, -kStep, 0, viewport_world());
        break;
    case Action::OrbitUp:
        controls_.orbit_step(camera, 0, kStep, viewport_world());
        break;
    case Action::OrbitDown:
        controls_.orbit_step(camera, 0, -kStep, viewport_world());
        break;
    case Action::ZoomIn:
    case Action::ZoomOut:
        controls_.zoom(camera, action == Action::ZoomIn ? 1.0f : -1.0f, viewport_world());
        break;
    case Action::Fly:
        controls_.start_flying(camera);
        renderer_.capture_mouse(true);
        break;
    default:
        break;
    }
}

void EditorApp::start_placing_selected_asset() {
    if (!tools_) {
        log_.add("placing needs an open map");
        return;
    }
    const std::string path = workspace_ ? browser_.selected_prototype(*workspace_) : std::string();
    if (path.empty()) {
        log_.add("select a prototype in the asset browser to place it");
        return;
    }
    tools_->place(path);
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

void EditorApp::edit_menu() {
    const bool open = ImGui::BeginMenu("Edit");
    ui_mark("menu.edit");
    if (!open) {
        return;
    }
    if (const auto* d = marker_draft(true); d && d->active) {
        ImGui::BeginDisabled(d->undo.empty());
        menu_item(Action::Undo);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(d->redo.empty());
        menu_item(Action::Redo);
        ImGui::EndDisabled();
        for (auto action : {Action::ModalGrab, Action::ModalRotate, Action::ModalScale, Action::Cut,
                            Action::Copy, Action::Paste, Action::Duplicate, Action::DuplicateGrab,
                            Action::Delete, Action::SelectAll, Action::Deselect, Action::Hide,
                            Action::UnhideAll, Action::Lock}) menu_item(action);
        ImGui::EndMenu();
        return;
    }
    const bool map = view_ && view_->document();
    editor::CommandStack* history = map          ? view_->history()
                                    : lights_    ? &lights_->history()
                                    : editable() ? &document_->history()
                                                 : nullptr;
    const bool undo = history && history->can_undo(), redo = history && history->can_redo();
    const std::string undo_text = undo ? "Undo " + history->label(history->position() - 1) : "Undo";
    const std::string redo_text = redo ? "Redo " + history->label(history->position()) : "Redo";
    if (ImGui::MenuItem(undo_text.c_str(), key_text(binding(Action::Undo).chord).c_str(), false, undo)) {
        run(Action::Undo);
    }
    ui_mark("action.Undo");
    if (ImGui::MenuItem(redo_text.c_str(), key_text(binding(Action::Redo).chord).c_str(), false, redo)) {
        run(Action::Redo);
    }
    ImGui::Separator();
    if (lights_) {
        for (const Action a :
             {Action::ModalGrab, Action::ModalRotate, Action::ModalScale, Action::Cut, Action::Copy,
              Action::Paste, Action::Duplicate, Action::DuplicateGrab, Action::Mirror, Action::Hide,
              Action::UnhideAll, Action::Delete, Action::SelectAll, Action::Deselect}) {
            ImGui::BeginDisabled(!lights_->can(a));
            menu_item(a);
            ImGui::EndDisabled();
        }
        ImGui::EndMenu();
        return;
    }
    if (!map) {
        ImGui::BeginDisabled(!history || document_->document().selection().empty());
        menu_item(Action::Delete);
        ImGui::EndDisabled();
        ImGui::EndMenu();
        return;
    }
    ImGui::BeginDisabled(!tools_);
    for (const Action a : {Action::ModalGrab, Action::ModalRotate, Action::ModalScale, Action::Cut,
                           Action::Copy, Action::Paste, Action::Duplicate, Action::DuplicateGrab,
                           Action::Delete, Action::SelectAll, Action::Deselect}) {
        menu_item(a);
    }
    ImGui::Separator();
    for (const Action a : {Action::Group, Action::Ungroup, Action::Hide, Action::UnhideAll, Action::Lock,
                           Action::DropToSurface}) {
        menu_item(a);
    }
    const bool align = ImGui::BeginMenu("Align");
    ui_mark("menu.align");
    if (align) {
        for (int a = static_cast<int>(Action::AlignMinX); a <= static_cast<int>(Action::AlignMaxZ); ++a) {
            menu_item(static_cast<Action>(a));
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Distribute")) {
        for (int a = static_cast<int>(Action::DistributeX); a <= static_cast<int>(Action::DistributeGapsZ);
             ++a) {
            menu_item(static_cast<Action>(a));
        }
        ImGui::EndMenu();
    }
    ImGui::Separator();
    menu_item(Action::Place);
    menu_item(Action::Palette);
    ImGui::EndDisabled();
    ImGui::EndMenu();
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
        ImGui::BeginDisabled(!workspace_ || workspace_->roots.empty());
        menu_item(Action::NewPrototype);
        ImGui::EndDisabled();
        ImGui::Separator();
        const bool map = view_ && view_->document();
        auto* markers = marker_draft(true);
        ImGui::BeginDisabled(!(markers && markers->list != markers->saved) &&
                             (lights_ ? !lights_->file() : !map && !document_));
        menu_item(Action::Save);
        ImGui::EndDisabled();
        const auto* project = workspace_ ? workspace_->project.get() : nullptr;
        const bool can_bake = project && !project->read_only() && !bake_job_.valid() &&
                              !map_edited() && !(lights_ && lights_->dirty()) && !pending_recovery();
        if (ImGui::MenuItem("Bake saved project", nullptr, false, can_bake)) {
            auto below = setup_.below;
            if (!setup_.base.empty()) {
                below.insert(below.begin(), setup_.base);
            }
            bake_root_ = project->folder();
            show_problems_ = true;
            bake_job_ = std::async(std::launch::async, bake::project, bake_root_, std::move(below));
        }
        ui_mark("menu.bake");
        tip("Prepares the maps and textures of this project for quick loading. Save first.");
        ImGui::BeginDisabled(!project || package_.is_open() || map_edited() || (lights_ && lights_->dirty()));
        if (ImGui::MenuItem("Pack mod...")) {
            auto below = setup_.below;
            if (!setup_.base.empty()) {
                below.insert(below.begin(), setup_.base);
            }
            package_.open(project->folder(), std::move(below));
        }
        ui_mark("menu.pack");
        tip("One .oemod file for players, or a clean folder: shows first what the mod does not use. Save first.");
        ImGui::EndDisabled();
        menu_item(Action::Quit);
        ImGui::EndMenu();
    }
    edit_menu();
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Outliner", nullptr, &preferences_.show_outliner);
        ImGui::MenuItem("Properties", "N", &preferences_.show_inspector);
        ImGui::MenuItem("Asset browser", nullptr, &preferences_.show_assets);
        ImGui::BeginDisabled(!preferences_.show_assets);
        const auto icons = [&](const char* label, const char* key, int step) {
            if (ImGui::MenuItem(label, platform_keys(key).c_str())) {
                browser_.resize_icons(step);
            }
            tip("The asset browser's pictures. The keys and Ctrl with the wheel work with the pointer over it.");
        };
        icons("Larger icons", "Ctrl++", 1);
        icons("Smaller icons", "Ctrl+-", -1);
        icons("Normal icons", "Ctrl+0", 0);
        ImGui::EndDisabled();
        ImGui::MenuItem("Log", nullptr, &preferences_.show_log);
        ImGui::MenuItem("Problems", nullptr, &show_problems_);
        ImGui::Separator();
        layer_menu();
        ImGui::BeginDisabled(!view_);
        const bool views = ImGui::BeginMenu("Camera");
        ui_mark("menu.camera");
        if (views) {
            for (const Action v : {Action::ViewFront, Action::ViewBack, Action::ViewRight, Action::ViewLeft,
                                   Action::ViewTop, Action::ViewBottom, Action::ViewOrtho}) {
                menu_item(v);
            }
            ImGui::Separator();
            menu_item(Action::Fly);
            tip("WASD moves, Q and E go down and up, Shift faster, Alt slower, the wheel changes the "
                "speed. Click or Enter: stay. Right click or Esc: go back.");
            ImGui::MenuItem("Trackball", nullptr, &preferences_.orbit_trackball);
            tip("Orbit freely; off: Z stays up");
            ImGui::MenuItem("Zoom to mouse", nullptr, &preferences_.zoom_to_pointer);
            tip("Zoom towards the pointer instead of the middle");
            ImGui::MenuItem("Orbit selection", nullptr, &preferences_.orbit_selection);
            tip("Orbit around the selected objects");
            ImGui::MenuItem("Auto depth", nullptr, &preferences_.auto_depth);
            tip("Orbit, pan and zoom around what is under the pointer");
            ImGui::MenuItem("Smooth views", nullptr, &preferences_.smooth_views);
            tip("View changes glide");
            ImGui::Separator();
            ImGui::MenuItem("Emulate numpad", nullptr, &preferences_.emulate_numpad);
            tip("1, 3, 7, 5 and . on the number row work as on a numpad");
            const bool navigation = ImGui::BeginMenu("Scrolling");
            tip("Touchpad: two fingers orbit, with Shift pan, with Ctrl zoom; pinch zooms. "
                "Mouse: the middle button orbits, with Shift pans, with Ctrl zooms; the wheel zooms.");
            if (navigation) {
                static constexpr const char* kNames[] = {"Automatic", "Touchpad", "Mouse"};
                for (std::size_t i = 0; i < std::size(kNames); ++i) {
                    const auto value = static_cast<editor::Navigation>(i);
                    if (ImGui::MenuItem(kNames[i], nullptr, preferences_.navigation == value)) {
                        preferences_.navigation = value;
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
        ImGui::EndDisabled();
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
    workspace_tabs();
    if (const editor::Project* p = workspace_ ? workspace_->project.get() : nullptr) {
        ImGui::Separator();
        ImGui::TextDisabled("%s%s%s%s", p->info().name.c_str(), p->info().version.empty() ? "" : " ",
                            p->info().version.c_str(), p->read_only() ? " (read only)" : "");
    }
    if (view_ && view_->document()) {
        ImGui::Separator();
        const std::string shown = editor::is_native_map(view_path_)
                                      ? view_path_.substr(0, view_path_.find_last_of('/'))
                                      : view_path_;
        ImGui::TextDisabled("%s%s", shown.substr(shown.find_last_of("/:") + 1).c_str(),
                            map_edited() ? "*" : "");
        tip(map_edited() ? "Unsaved changes" : view_path_.c_str());
    }
    if (lights_) {
        ImGui::Separator();
        ImGui::TextDisabled("%s%s", lights_->name().c_str(), lights_->dirty() ? "*" : "");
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
        title += " - " + view_path_ + (map_edited() ? "*" : "");
    }
    if (lights_) {
        title += " - " + lights_->name() + (lights_->dirty() ? "*" : "");
    }
    if (document_) {
        title += " - " + document_->file().filename().string() + (document_->dirty() ? "*" : "");
    }
    if (markers_dirty()) title += " - Markers*";
    if (title != title_) {
        title_ = std::move(title);
        renderer_.set_title(title_.c_str());
    }
}

void EditorApp::viewport_panel(double time, float dt) {
    if (view_) {
        view_->pump(10, log_); // also while the panel is closed or covered
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool visible = ImGui::Begin(window_name("Viewport").c_str(), nullptr,
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    const ImVec2 size = ImGui::GetContentRegionAvail();
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    const auto width = static_cast<std::uint32_t>(std::max(0.0f, size.x * scale.x));
    const auto height = static_cast<std::uint32_t>(std::max(0.0f, size.y * scale.y));
    if (visible && view_ && width > 0 && height > 0) {
        viewer::Scene& scene = view_->scene();
        // The settings row above the picture.
        std::function<void()> add_marker;
        if (auto* d = marker_draft(); d && d->error.empty() && tools_) {
            add_marker = [this, d] {
                tools_->cancel();
                tools_->areas().cancel();
                tool_settings_.measuring = false;
                view_->document()->selection().clear();
                d->selected.clear();
                d->placing = d->visible = d->active = true;
            };
        }
        const bool map = view_->document() != nullptr;
        if (map || lights_) {
            ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + 8, ImGui::GetCursorPosY() + 3));
            if (map) {
                ImGui::BeginDisabled(!tools_);
                if (tools_) {
                    tools_->header();
                    ImGui::SameLine();
                }
                ImGui::EndDisabled();
            } else {
                lights_->header();
                same_line_if_fits(ImGui::GetFrameHeight());
            }
            if (icon_button("Environment", Icon::Environment)) {
                ImGui::OpenPopup("environment");
            }
            ui_mark("tool.Environment");
            tip("Time of day and weather of the preview");
            environment_popup();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 1);
        }
        const ImVec2 picture_size = ImGui::GetContentRegionAvail();
        const auto picture_width = static_cast<std::uint32_t>(std::max(1.0f, picture_size.x * scale.x));
        const auto picture_height = static_cast<std::uint32_t>(std::max(1.0f, picture_size.y * scale.y));
        const ImVec2 from = ImGui::GetCursorScreenPos();
        const ImVec2 to(from.x + picture_size.x, from.y + picture_size.y);
        // The navigation gizmo first: what is submitted first gets the pointer. Its buttons are
        // drawn on a layer above the picture.
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->ChannelsSplit(2);
        draw->ChannelsSetCurrent(1);
        controls_.options = {preferences_.orbit_trackball, preferences_.zoom_to_pointer,
                             preferences_.orbit_selection, preferences_.auto_depth,
                             preferences_.smooth_views};
        controls_.update(scene.camera, dt);
        const Vec2 at{from.x, from.y}, extent{picture_size.x, picture_size.y};
        picture_from_ = at;
        picture_extent_ = extent;
        const bool frame =
            nav_.controls(scene.camera, controls_, viewport_world(), from, picture_size, !view_->document());
        if (view_path_.empty() && !lights_) {
            draw->ChannelsSetCurrent(1);
            const ImVec2 back = ImGui::GetCursorScreenPos();
            start_card(from, picture_size);
            ImGui::SetCursorScreenPos(back);
        }
        draw->ChannelsSetCurrent(0);
        // The tool column, on the picture's left; submitted first, so that it gets the pointer.
        if (map ? tools_ != nullptr : lights_ && lights_->vehicle()) {
            draw->ChannelsSetCurrent(1);
            const float side = ImGui::GetFrameHeight() * 1.6f;
            const ImVec2 back = ImGui::GetCursorScreenPos();
            ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(32, 33, 36, 225));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 2));
            ImGui::SetCursorScreenPos(ImVec2(from.x + 8, from.y + 8));
            ImGui::BeginGroup();
            if (map) {
                const bool terrain = tools_->terrain_active();
                tools_->shelf(add_marker, side);
                if (!terrain && tools_->terrain_active()) { // its settings are there
                    preferences_.show_inspector = true;
                    sidebar_tab_ = SidebarTab::Object;
                }
            } else {
                lights_->shelf(side);
            }
            ImGui::EndGroup();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            ImGui::SetCursorScreenPos(back);
            draw->ChannelsSetCurrent(0);
        }
        // A button over the whole picture keeps drags in the viewport (they would move the window).
        ImGui::InvisibleButton("view", ImVec2(std::max(1.0f, picture_size.x), std::max(1.0f, picture_size.y)),
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                   ImGuiButtonFlags_MouseButtonMiddle);
        ui_mark("viewport");
        // Flying has the pointer: its clicks only end it.
        const bool consumed = !controls_.flying() && marker_viewport(at, extent);
        if (!consumed && tools_ && !controls_.flying()) {
            tools_->viewport({from.x, from.y}, {picture_size.x, picture_size.y});
        }
        if (!consumed && lights_ && !controls_.flying()) {
            lights_->viewport({from.x, from.y}, {picture_size.x, picture_size.y});
        }
        control_camera(dt);
        if (frame) {
            run(Action::FrameSelection);
        }

        const float aspect = static_cast<float>(picture_width) / static_cast<float>(picture_height);
        scene.advance_sun(dt);
        scene.update(renderer_, lights_ && lights_->vehicle() ? lights_->animation_time(dt) : time * 1000);
        auto params = view_->frame_params(environment_, aspect, picture_height, time, dt, false);
        if (lights_) {
            lights_->light(params, aspect, picture_height, time, dt);
        }
        const auto* shadows = scene.shadow_frame(aspect, picture_height, dt);
        const auto picture =
            renderer_.draw_to_view(0, params, scene.visible(aspect), picture_width, picture_height, shadows);
        if (picture) {
            draw->AddImage(ImTextureRef(static_cast<ImTextureID>(*picture)), from, to);
        } else if (picture.error().message != view_error_) {
            view_error_ = picture.error().message;
            log_.add("viewport: " + view_error_);
        }
        view_->draw_overlay(*draw, {from.x, from.y}, {picture_size.x, picture_size.y});
        draw_markers(*draw, {from.x, from.y}, {picture_size.x, picture_size.y});
        if (tools_) {
            tools_->draw(*draw, {from.x, from.y}, {picture_size.x, picture_size.y});
        }
        if (lights_) {
            lights_->draw(*draw, {from.x, from.y}, {picture_size.x, picture_size.y}, time);
        }
        if (const std::string message = controls_.take_message(); !message.empty()) {
            log_.add(message);
        }
        draw->ChannelsSetCurrent(1);
        nav_.draw(*draw, scene.camera);
        draw->ChannelsSetCurrent(0);
        // What is going on, on dark plates: at the top what the tool wants, at the bottom what was said.
        const float pad = ImGui::GetStyle().ItemSpacing.x + ImGui::GetFrameHeight() * 1.6f + 8;
        float line = from.y + 8;
        const std::string state =
            !view_path_.empty() && !view_->loaded() ? "Loading " + view_path_ : std::string();
        if (!state.empty()) {
            line += plate_text(*draw, ImVec2(from.x + pad, line), IM_COL32(230, 230, 230, 255), state.c_str()) + 4;
        }
        if (const std::string hint = tools_    ? tools_->hint()
                                     : lights_ ? lights_->hint()
                                               : std::string();
            !hint.empty()) {
            plate_text(*draw, ImVec2(from.x + pad, line), IM_COL32(255, 230, 120, 255), platform_keys(hint).c_str());
        }
        if (log_.says() != said_) {
            said_ = log_.says();
            said_at_ = ImGui::GetTime();
        }
        constexpr double kSaySeconds = 5;
        if (said_ != 0 && ImGui::GetTime() - said_at_ < kSaySeconds) {
            const std::string& last = log_.said();
            const std::string shown = last.size() > 160 ? last.substr(0, 157) + "..." : last;
            plate_text(*draw, ImVec2(from.x + 8, to.y - ImGui::GetFrameHeight() - 8), IM_COL32(230, 230, 230, 255),
                       shown.c_str());
        }
        draw->ChannelsMerge();
    }
    ImGui::End();
}

editor::ViewportWorld EditorApp::viewport_world() {
    editor::ViewportWorld world;
    if (!view_) {
        return world;
    }
    world.min_distance = view_->scene().zoom_min;
    world.max_distance = view_->scene().zoom_max;
    world.selection = selected_position();
    if (const editor::MapDocument* d = view_->document(); d && d->selection().size() > 1) {
        Vec3 sum{};
        float n = 0;
        for (const editor::ElementId id : d->selection().ids()) {
            if (const editor::MapElement* e = d->find(id)) {
                sum = render::operator+(sum, e->position);
                n += 1;
            }
        }
        if (n > 0) {
            world.selection = render::operator*(sum, 1 / n);
        }
    }
    world.surface_at = [this](Vec2 at) { return view_->surface_at(at, picture_extent_, {}); };
    return world;
}

void EditorApp::gliding(const std::function<void()>& move) {
    if (!view_) {
        move();
        return;
    }
    render::Camera& camera = view_->scene().camera;
    const render::Camera before = camera;
    camera = controls_.goal(camera); // frame as seen where the view is heading
    move();
    controls_.glide(camera, before);
}

// The devices to the camera; what does what is oe/editor/viewport_controller.hpp's. The item just
// submitted is the picture's.
void EditorApp::control_camera(float dt) {
    const ImGuiIO& io = ImGui::GetIO();
    render::Camera& camera = view_->scene().camera;
    if (controls_.flying()) {
        fly(dt);
        return;
    }
    editor::ViewportInput in;
    in.pointer = {io.MousePos.x - picture_from_.x, io.MousePos.y - picture_from_.y};
    in.size = picture_extent_;
    // Alt with the left button stands for the middle one, unless a tool drags with it.
    const bool stands_in = io.KeyAlt && ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
                           !(tools_ && tools_->owns_left()) && !(lights_ && lights_->owns_left()) &&
                           io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] >= 16;
    in.middle = ImGui::IsItemActive() && (ImGui::IsMouseDown(ImGuiMouseButton_Middle) || stands_in);
    in.drag = {io.MouseDelta.x, io.MouseDelta.y};
    in.shift = io.KeyShift;
    in.command = io.KeyCtrl || io.KeySuper;
    in.time = ImGui::GetTime();
    if (ImGui::IsItemHovered()) { // the lists scroll themselves
        const float x = io.MouseWheelH, y = io.MouseWheel;
        if (x != 0 || y != 0) {
            in.scroll = {x, y};
            in.touchpad = preferences_.navigation == editor::Navigation::Touchpad ||
                          (preferences_.navigation == editor::Navigation::Auto &&
                           scroll_source_.touchpad(x, y, in.time));
        }
        in.pinch = pinch_;
    }
    controls_.input(camera, in, viewport_world());
}

void EditorApp::fly(float dt) {
    const ImGuiIO& io = ImGui::GetIO();
    const auto axis = [](ImGuiKey plus, ImGuiKey minus) {
        return (ImGui::IsKeyDown(plus) ? 1.0f : 0.0f) - (ImGui::IsKeyDown(minus) ? 1.0f : 0.0f);
    };
    render::Camera& camera = view_->scene().camera;
    editor::FlyInput in;
    // A captured pointer reports its own movement; a script moves ImGui's.
    in.look = motion_.x != 0 || motion_.y != 0 ? motion_ : Vec2{io.MouseDelta.x, io.MouseDelta.y};
    in.right = axis(ImGuiKey_D, ImGuiKey_A);
    in.forward = axis(ImGuiKey_W, ImGuiKey_S);
    in.up = axis(ImGuiKey_E, ImGuiKey_Q);
    in.fast = io.KeyShift;
    in.slow = io.KeyAlt;
    in.wheel = io.MouseWheel;
    in.dt = dt;
    controls_.fly(camera, in, viewport_world());
    // On release, so that the click does nothing else.
    const bool stay = ImGui::IsMouseReleased(ImGuiMouseButton_Left) ||
                      ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                      ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
    const bool back =
        ImGui::IsMouseReleased(ImGuiMouseButton_Right) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (stay || back) {
        controls_.stop_flying(camera, stay);
        renderer_.capture_mouse(false);
    }
}

std::optional<EditorApp::CameraState> EditorApp::camera_state() const {
    if (!view_) {
        return std::nullopt;
    }
    const render::Camera& c = view_->scene().camera;
    return CameraState{c.yaw(), c.pitch(), c.distance, c.pivot};
}

void EditorApp::asset_panel() {
    if (!preferences_.show_assets) {
        return;
    }
    if (ImGui::Begin(window_name("Asset browser").c_str())) {
        browser_.draw(workspace_.get());
    }
    ImGui::End();
}

void EditorApp::new_prototype(const NewPrefill& prefill) {
    if (workspace_ && !workspace_->roots.empty()) {
        new_dialog_.open(prefill);
    }
}

void EditorApp::new_prototype_popup() {
    if (!workspace_) {
        return;
    }
    switch (new_dialog_.draw(*workspace_, renderer_)) {
    case NewPrototypeDialog::Outcome::Created:
        log_.add("created " + new_dialog_.created_file());
        files_stale_ = true; // mounted again before it is shown
        workspace_->rescan();
        browser_.select(new_dialog_.created_file());
        edit_new_ = new_dialog_.created();
        edit_new_lights_ = false;
        show_model(edit_new_);
        break;
    case NewPrototypeDialog::Outcome::NewMod:
        show_dialog(true);
        break;
    case NewPrototypeDialog::Outcome::OpenMod:
        show_dialog(false);
        break;
    case NewPrototypeDialog::Outcome::None:
        break;
    }
    if (new_dialog_.take_imported()) {
        files_stale_ = true;
        workspace_->rescan();
    }
}

void EditorApp::edit_new_prototype() {
    // It may still wait for the question about unsaved changes.
    if (edit_new_.empty() || show_pending_ || !view_ || view_is_map_ || view_path_ != edit_new_) {
        return;
    }
    edit_new_.clear();
    if (can_edit_lights()) {
        enter_prototype(edit_new_lights_); // false: the whole prototype, not only its lights
    }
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

// With nothing open: what to open.
void EditorApp::start_card(ImVec2 from, ImVec2 size) {
    const float em = ImGui::GetFontSize();
    const float width = std::min(26 * em, size.x - 12 * em);
    if (width < 12 * em || size.y < 14 * em) {
        return;
    }
    ImGui::SetCursorScreenPos(ImVec2(std::floor(from.x + (size.x - width) / 2), std::floor(from.y + size.y * 0.14f)));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(32, 33, 36, 245));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em, em));
    if (ImGui::BeginChild("start", ImVec2(width, 0),
                          ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding)) {
        const bool listed = assets_listed();
        if (listed) {
            if (start_maps_age_-- <= 0) { // reads folders: not every frame
                start_maps_ = map_paths();
                start_maps_age_ = 120;
            }
            ImGui::TextUnformatted("Open a map");
            constexpr float kRows = 8;
            const float rows = std::clamp(static_cast<float>(start_maps_.size()), 1.0f, kRows);
            if (ImGui::BeginListBox("##maps", ImVec2(-FLT_MIN, rows * ImGui::GetTextLineHeightWithSpacing() +
                                                                   2 * ImGui::GetStyle().FramePadding.y))) {
                std::string chosen;
                for (const std::string& path : start_maps_) {
                    if (ImGui::Selectable(path.c_str())) {
                        chosen = path;
                    }
                }
                ImGui::EndListBox();
                if (!chosen.empty()) {
                    open_map(chosen);
                }
            }
            tip("The mod's own maps come first");
        } else if (workspace_ && !workspace_->roots.empty()) {
            ImGui::TextDisabled("Reading the files...");
        } else if (!preferences_.recent_mods.empty()) {
            ImGui::TextUnformatted("Open a mod");
            const std::vector<std::string> recent = preferences_.recent_mods; // opening reorders it
            for (const std::string& folder : recent) {
                const auto slash = folder.find_last_of("/\\");
                const std::string name = slash == std::string::npos ? folder : folder.substr(slash + 1);
                if (ImGui::Selectable((name + "##" + folder).c_str())) {
                    if (const std::string error = open_mod(to_path(folder)); !error.empty()) {
                        log_.add(folder + ": " + error);
                    }
                }
                tip(folder.c_str());
            }
        }
        ImGui::Spacing();
        switch (button_row({{"Open mod...", "A mod's folder, old or new", "start.open_mod"},
                            {"New mod...", "An empty mod", "start.new_mod"},
                            {"New prototype", "A vehicle, object, person or house", "start.new_prototype", listed}})) {
        case 0:
            show_dialog(false);
            break;
        case 1:
            show_dialog(true);
            break;
        case 2:
            run(Action::NewPrototype);
            break;
        default:
            break;
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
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
            ImGui::TextDisabled("No maps");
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
    const auto first = codec::native::write_map(editor::flat_native_map());
    const auto saved = first ? editor::save_map_folder((*project)->folder() / "Maps" / "first", *first)
                             : Result<std::size_t>(first.error());
    if (!saved) {
        return "the first map: " + saved.error().message;
    }
    return open_mod((*project)->folder(), "Maps/first/map.toml");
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
    ImGui::InputText(prop("Folder", button_width("Browse...") + ImGui::GetStyle().ItemSpacing.x), folder_edit_.data(),
                     folder_edit_.size());
    ui_mark("dialog.folder");
    tip(create ? "A folder that is new or empty" : "A mod project or a legacy mod folder");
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
        ImGui::InputText(prop("Id"), id_edit_.data(), id_edit_.size());
        ui_mark("dialog.id");
        tip("Letters, digits and '_'");
        ImGui::InputText(prop("Name"), mod_name_edit_.data(), mod_name_edit_.size());
        ui_mark("dialog.name");
        ImGui::InputText(prop("Version"), version_edit_.data(), version_edit_.size());
        ImGui::InputText(prop("Author"), author_edit_.data(), author_edit_.size());
        ImGui::InputText(prop("Description"), info_edit_.data(), info_edit_.size());
    }
    if (!dialog_error_.empty()) {
        warning(dialog_error_.c_str());
    }
    bool close = false;
    const int pressed = dialog_footer(create ? "Create" : "Open", folder_edit_[0] != '\0');
    if (pressed > 0) {
        dialog_error_ = create ? create_mod() : open_mod(to_path(folder_edit_.data()));
        close = dialog_error_.empty();
    }
    if (pressed < 0) {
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
    if (ImGui::Begin(window_name("Outliner").c_str())) {
        if (lights_) {
            lights_->outliner([this] { marker_outliner(); });
        } else if (editor::MapDocument* map = view_ ? view_->document() : nullptr) {
            map_outliner(*map);
        } else if (can_edit_lights()) {
            if (wide_button("Edit prototype", "Shows its parts, markers and lights here", "outliner.edit")) {
                enter_prototype(false);
            }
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
            ImGui::TextDisabled("No map");
            help("File > Open map lists what is placed on one here.");
        }
    }
    ImGui::End();
}

void EditorApp::inspector_content() {
    if (auto* d = marker_draft(true); d && !d->selected.empty()) {
        marker_inspector(*d);
        return;
    }
    if (lights_) {
        lights_->inspector();
        return;
    }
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
        ImGui::InputText(prop("Name"), name_edit_.data(), name_edit_.size());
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
            const bool changed = ImGui::DragFloat2(prop("Position"), position);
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
        ImGui::TextDisabled("No selection");
    }
}

// Every step, the present one highlighted and the undone ones grey; a click goes there.
void EditorApp::history_content() {
        if (auto* d = marker_draft(true); d && d->active) {
            ImGui::TextDisabled("Position markers%s", d->list != d->saved ? " *" : "");
            ImGui::BeginDisabled(d->undo.empty());
            if (ImGui::Button("Undo")) marker_action(Action::Undo);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(d->redo.empty());
            if (ImGui::Button("Redo")) marker_action(Action::Redo);
            ImGui::EndDisabled();
            ImGui::TextDisabled("%zu of %zu edits", d->undo.size(), d->undo.size() + d->redo.size());
            return;
        }
        const bool map = view_ && view_->document();
        if (editor::CommandStack* shown = map          ? view_->history()
                                          : lights_    ? &lights_->history()
                                          : editable() ? &document_->history()
                                                       : nullptr) {
            editor::CommandStack& history = *shown;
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
            ImGui::TextDisabled("%zu steps", history.size());
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%zu KB in memory, %zu steps on disk", history.memory_used() / 1024,
                                  history.steps_on_disk());
            }
            history.jump(target); // after the list: it changes what the list shows
            if (map) {
                view_->sync();
            }
        } else {
            ImGui::TextDisabled("No document");
        }
}

editor::OpenDocument* EditorApp::pending_recovery() {
    if (lights_ && lights_->file() && lights_->file()->recovery_available()) {
        return lights_->file();
    }
    if (view_ && view_->waiting()) {
        return view_->file();
    }
    return document_ && document_->recovery_available() ? document_ : nullptr;
}

void EditorApp::recovery_popup() {
    constexpr const char* kTitle = "Recover changes?";
    editor::OpenDocument* document = pending_recovery();
    if (!document) {
        return;
    }
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const std::filesystem::path shown = document->file().filename() == "map.toml"
                                                ? document->file().parent_path().filename()
                                                : document->file().filename();
        const bool autosave = document->recovery_is_autosave();
        if (autosave) {
            ImGui::TextUnformatted(to_utf8(shown).c_str());
            ImGui::TextUnformatted("No usable journal. Recover the last autosave without undo history?");
        } else {
            ImGui::Text("%s: %zu unsaved", to_utf8(shown).c_str(), document->recovery_changes());
            help("Changes of an earlier run that were never saved");
        }
        if (!recovery_error_.empty()) {
            ImGui::TextUnformatted(recovery_error_.c_str());
        }
        ImGui::Spacing();
        const bool recover = ImGui::Button("Recover");
        ui_mark("recovery.recover");
        if (recover) {
            recovery_error_ = document->recover();
            log_.add(recovery_error_);
        }
        ImGui::SameLine();
        const bool discard = ImGui::Button("Discard");
        ui_mark("recovery.discard");
        if (discard) {
            document->discard_recovery();
            log_.add(autosave ? "autosave discarded"
                              : "unsaved changes discarded (kept as journal.discarded)");
        }
        const bool resolved = (recover || discard) && !document->recovery_available();
        if (resolved) {
            recovery_error_.clear();
            ImGui::CloseCurrentPopup();
        }
        if (resolved && view_ && view_->file() == document) {
            if (auto r = view_->resume(); !r) {
                log_.add(view_path_ + ": " + r.error().message);
                view_path_.clear();
                show_pending_ = true;
            }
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
        ImGui::TextUnformatted(document_->file().filename().string().c_str());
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

bool EditorApp::can_edit_lights() const {
    if (view_is_map_ || view_path_.size() < 4 || !view_) {
        return false;
    }
    std::string end = view_path_.substr(view_path_.size() - 4);
    std::transform(end.begin(), end.end(), end.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return end == ".e4p" || view_path_.ends_with(".oeproto.toml");
}

void EditorApp::edit_lights() {
    LightTools::Setup setup;
    setup.prototype = view_path_;
    setup.project = workspace_ ? workspace_->project.get() : nullptr;
    setup.cache_root = setup_.cache_root;
    setup.clip = &light_clip_;
    setup.workspace = workspace_.get();
    auto opened = LightTools::open(*view_, setup, log_);
    if (!opened) {
        log_.add("lights: " + opened.error().message);
        return;
    }
    lights_ = std::move(*opened);
    focus_sequencer_ = 3;
}

bool EditorApp::save_lights() {
    if (!lights_) {
        return false;
    }
    const bool fresh = lights_->file() && !std::filesystem::exists(lights_->file()->file());
    if (auto r = lights_->save(); !r) {
        log_.add("save: " + r.error().message);
        return false;
    }
    log_.add("saved " + lights_->name());
    files_stale_ = files_stale_ || fresh;
    return true;
}

void EditorApp::sequencer_panel() {
    if (context() != Context::Lights) {
        return;
    }
    if (ImGui::Begin(window_name("Sequencer").c_str())) {
        lights_->sequencer(ImGui::GetTime());
    }
    ImGui::End();
    if (focus_sequencer_ > 0 && --focus_sequencer_ == 0) {
        ImGui::SetWindowFocus(window_name("Sequencer").c_str());
    }
}

void EditorApp::lights_popups() {
    constexpr const char* kLegacy = "Convert prototype?";
    constexpr const char* kUnsaved = "Save lights?";
    if (ask_legacy_save_ && lights_) {
        if (!ImGui::IsPopupOpen(kLegacy)) {
            ImGui::OpenPopup(kLegacy);
        }
        if (ImGui::BeginPopupModal(kLegacy, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(lights_->name().c_str());
            help("This converts the prototype to the OpenEmery format in this legacy mod folder. "
                 "The .e4p stays; the game then uses the new file.");
            const int pressed = dialog_footer("Save", true, "legacy.save", "legacy.cancel");
            if (pressed > 0) {
                save_lights();
            }
            if (pressed != 0) {
                ask_legacy_save_ = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    if (!ask_lights_ || !lights_) {
        ask_lights_ = false;
        return;
    }
    if (!ImGui::IsPopupOpen(kUnsaved)) {
        ImGui::OpenPopup(kUnsaved);
    }
    if (ImGui::BeginPopupModal(kUnsaved, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(lights_->name().c_str());
        if (!lights_->read_only_reason().empty()) {
            ImGui::TextDisabled("Read only");
            help(lights_->read_only_reason().c_str());
        } else if (lights_->adds_to_legacy_mod()) {
            ImGui::TextDisabled("Converts it");
            help("Saving writes the prototype in the OpenEmery format into the legacy mod folder; the .e4p stays.");
        }
        bool done = false, go_on = false;
        const int pressed = save_footer(lights_->read_only_reason().empty(), "unsaved.save", "unsaved.dont_save",
                                        "unsaved.cancel");
        if (pressed == 1) {
            go_on = save_lights();
            done = true;
        }
        if (pressed == 2) {
            if (editor::OpenDocument* file = lights_->file()) {
                file->discard_changes();
            }
            lights_->history().clear(); // it counts as unchanged now
            close_lights_ = true;       // what it holds is not what the file has
            go_on = done = true;
        }
        done = done || pressed < 0;
        if (done) {
            ask_lights_ = false;
            const std::function<void()> then = std::exchange(after_lights_, nullptr);
            if (go_on && then) {
                then();
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void EditorApp::map_popup() {
    constexpr const char* kTitle = "Save map?";
    if (!ask_map_) {
        return;
    }
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(view_path_.c_str());
        const std::string refusal = map_save_refusal();
        if (!refusal.empty()) {
            ImGui::TextDisabled("Cannot be saved");
            help(refusal.c_str());
        } else if (view_ && !view_->file()) {
            ImGui::TextDisabled("Saves as %s/", imported_map_folder().c_str());
            help("A new native map in the open mod.");
        }
        bool done = false, go_on = false;
        const int pressed = save_footer(refusal.empty(), "map.save", "map.drop", "map.keep");
        if (pressed == 1) {
            go_on = save_map();
            done = true;
        }
        if (pressed == 2) {
            if (editor::OpenDocument* file = view_->file()) {
                file->discard_changes();
            }
            view_->history()->clear(); // it counts as unchanged now
            go_on = done = true;
        }
        done = done || pressed < 0;
        if (done) {
            ask_map_ = false;
            const std::function<void()> then = std::exchange(after_map_, nullptr);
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
    if (ImGui::Begin(window_name("Log").c_str())) {
        const bool at_end = ImGui::GetScrollY() >= ImGui::GetScrollMaxY();
        // Wrapped lines differ in height, so no clipper: only the last lines are laid out.
        constexpr std::size_t kShown = 500;
        const std::size_t count = log_.lines().size();
        ImGui::PushTextWrapPos(0);
        for (std::size_t i = count > kShown ? count - kShown : 0; i < count; ++i) {
            ImGui::TextUnformatted(log_.lines()[i].c_str());
        }
        ImGui::PopTextWrapPos();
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
        ImGui::TextUnformatted("oe-editor");
        ImGui::Text("Renderer: %s. Dear ImGui %s.", renderer_.backend().c_str(), ImGui::GetVersion());
        ImGui::TextUnformatted("Part of OpenEmery");
        help("OpenEmery ships no game data: you supply your own copy of the game.");
        ImGui::Spacing();
        if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

} // namespace oe::editor_app
