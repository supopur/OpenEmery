#include "editor_app.hpp"
#include "oe/vfs/path.hpp"

#include <utility>

namespace oe::editor_app {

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
    if (materials_) {
        materials_->stop_reading(); // the files are mounted anew below
    }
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

} // namespace oe::editor_app
