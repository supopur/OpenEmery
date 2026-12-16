#include "workspace.hpp"

#include <utility>

namespace oe::editor_app {

Workspace::Workspace(drivers::Renderer& renderer, const WorkspaceSetup& setup,
                     std::unique_ptr<editor::Project> open_project)
    : project(std::move(open_project)) {
    if (!setup.base.empty()) {
        roots.push_back({setup.base, false});
    }
    for (const auto& folder : setup.below) {
        roots.push_back({folder, true});
    }
    if (project) {
        roots.push_back({project->folder(), true});
    }
    for (const auto& root : roots) {
        if (auto mount = vfs::DirectoryMount::open(root.folder)) {
            files.add_mount(root.mod ? "mod" : "base", std::move(*mount));
        }
    }
    // Caches: in the project; for a read-only mod or the game alone, under the editor's own folder.
    std::filesystem::path cache;
    if (project) {
        cache = project->state_folder().empty() ? std::filesystem::path() : project->state_folder() / "cache";
    } else if (!setup.cache_root.empty()) {
        cache = setup.cache_root / "base";
    }
    scan = std::make_unique<editor::AssetScan>(roots, cache.empty() ? cache : cache / "assets.bin");
    thumbnails = std::make_unique<Thumbnails>(
        renderer, files, editor::ThumbnailCache(cache.empty() ? cache : cache / "thumbnails"));
}

bool Workspace::refresh() {
    if (auto newer = scan->take()) {
        index = std::move(newer);
        return true;
    }
    return false;
}

} // namespace oe::editor_app
