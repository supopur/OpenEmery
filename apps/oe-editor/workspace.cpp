#include "workspace.hpp"

#include "oe/drivers/renderer.hpp"

#include <cstdio>
#include <utility>

namespace oe::editor_app {

Workspace::Workspace(drivers::Renderer& renderer, const WorkspaceSetup& setup,
                     std::unique_ptr<editor::Project> open_project)
    : project(std::move(open_project)) {
    if (setup.graphics.mod_shaders) {
        shaders_ = std::make_unique<drivers::ModShaderSession>(drivers::graphics_preferences_folder(), false);
    }
    if (!setup.base.empty()) {
        roots.push_back({setup.base, false});
    }
    for (const auto& folder : setup.below) {
        roots.push_back({folder, true});
    }
    if (project) {
        roots.push_back({project->folder(), true});
    }
    mount();
    load_shaders(renderer);
    // Caches: in the project; for a read-only mod or the game alone, under the editor's own folder.
    std::filesystem::path cache;
    if (project) {
        cache = project->state_folder().empty() ? std::filesystem::path() : project->state_folder() / "cache";
    } else if (!setup.cache_root.empty()) {
        cache = setup.cache_root / "base";
    }
    index_cache_ = cache.empty() ? cache : cache / "assets.bin";
    rescan();
    thumbnail_folder_ = cache.empty() ? cache : cache / "thumbnails";
    thumbnails = std::make_unique<Thumbnails>(renderer, files, editor::ThumbnailCache(thumbnail_folder_));
}

void Workspace::mount() {
    for (const auto& root : roots) {
        if (auto mounted = vfs::DirectoryMount::open(root.folder)) {
            files.add_mount(root.mod ? "mod" : "base", std::move(*mounted));
        }
    }
    auto top = std::make_unique<LiveMount>();
    live = top.get();
    files.add_mount("mod", std::move(top));
}

void Workspace::remount(drivers::Renderer& renderer) {
    thumbnails.reset(); // it reads them too
    files = vfs::Vfs{};
    mount();
    load_shaders(renderer);
    thumbnails = std::make_unique<Thumbnails>(renderer, files, editor::ThumbnailCache(thumbnail_folder_));
}

void Workspace::load_shaders(drivers::Renderer& renderer) {
    if (!shaders_) {
        return;
    }
    renderer.reload_mod_shaders(shaders_->load(files, true));
    for (const auto& message : renderer.mod_shader_messages()) {
        std::fprintf(stderr, "Mod shaders: %s\n", drivers::describe(message).c_str());
    }
}

void Workspace::rescan() {
    scan.reset(); // the old one first: both write the cache file
    scan = std::make_unique<editor::AssetScan>(roots, index_cache_);
}

bool Workspace::refresh() {
    if (auto newer = scan->take()) {
        index = std::move(newer);
        return true;
    }
    return false;
}

} // namespace oe::editor_app
