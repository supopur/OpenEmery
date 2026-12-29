#include "editor_app.hpp"

#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/editor/map_files.hpp"
#include "oe/editor/rename_asset.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>
#include <utility>

namespace oe::editor_app {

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

} // namespace oe::editor_app
