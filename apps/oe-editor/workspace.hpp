#pragma once
// What is open in the editor: the base game, the mod project over it, the asset database of both
// and their thumbnails. Replaced as a whole when another mod is opened.

#include "live_mount.hpp"
#include "thumbnails.hpp"

#include "oe/drivers/mod_session.hpp"
#include "oe/editor/asset_index.hpp"
#include "oe/editor/project.hpp"
#include "oe/render/graphics_settings.hpp"

#include <memory>
#include <vector>

namespace oe::editor_app {

struct WorkspaceSetup {
    std::filesystem::path base;               // the game's Data folder; empty for none
    std::vector<std::filesystem::path> below; // mods mounted under the project
    std::filesystem::path cache_root;         // for caches outside projects; empty for none
    render::GraphicsSettings graphics;        // the user's saved settings: the viewport reads them
};

struct Workspace {
    // `project` may be null (the base game alone).
    Workspace(drivers::Renderer& renderer, const WorkspaceSetup& setup,
              std::unique_ptr<editor::Project> project);

    // Reads the folders again, for a file that was written into the mod. No view may be open: it
    // reads the files on threads of its own.
    void remount(drivers::Renderer& renderer);
    // Lists the files again, for ones written since; the old index stays until the new one is there.
    void rescan();
    // Takes what the background scan has found since the last call.
    bool refresh();

    std::unique_ptr<editor::Project> project;
    vfs::Vfs files;
    // Files made while the editor runs, on top of `files` (which lists its folders once). Owned by `files`.
    LiveMount* live = nullptr;
    std::vector<editor::AssetRoot> roots;
    std::unique_ptr<editor::AssetScan> scan;
    std::shared_ptr<const editor::AssetIndex> index; // null until the first listing
    std::unique_ptr<Thumbnails> thumbnails;          // uses `files`: declared after it

  private:
    void mount();
    // The same mod shaders the game would run for these folders (the player's switch and trust).
    void load_shaders(drivers::Renderer& renderer);
    std::unique_ptr<drivers::ModShaderSession> shaders_; // null while mod shaders are off
    std::filesystem::path thumbnail_folder_, index_cache_;
};

} // namespace oe::editor_app
