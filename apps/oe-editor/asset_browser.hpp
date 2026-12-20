#pragma once
// The asset browser panel: search and filters, a grid of thumbnails, and what the selected asset
// uses and is used by.

#include "workspace.hpp"

#include "oe/codec/gltf/gltf.hpp"
#include "oe/editor/asset_index.hpp"

#include <array>
#include <string>
#include <utility>
#include <vector>

namespace oe::editor_app {

class AssetBrowser {
  public:
    // The panel's content, inside its window.
    void draw(Workspace* workspace);
    void set_query(const std::string& query);
    void set_kinds(unsigned mask) { kinds_ = mask, dirty_ = true; }
    void select(std::string path) { selected_ = std::move(path), scroll_to_selected_ = true; }
    // The map that was double-clicked or asked to be opened since the last call, as a path in the
    // open mod's files; else "".
    std::string take_open_map() { return std::exchange(open_map_, {}); }
    // The selected asset, if it is a prototype, as a path in the open mod's files; else "".
    std::string selected_prototype(const Workspace& workspace) const;
    // The prototype asked to be placed since the last call ("Place"), as above; else "".
    std::string take_place() { return std::exchange(place_, {}); }
    // A prototype or model to open on its own, for editing or preview.
    std::string take_edit() { return std::exchange(edit_, {}); }
    // A glTF model whose import settings were saved and should be reloaded live.
    std::string take_reimport() { return std::exchange(reimport_, {}); }
    // A file of the mod that "Rename" was asked for, as its path in the mod; else "".
    std::string take_rename() { return std::exchange(rename_, {}); }
    // Another workspace: the results are of the old one.
    void reset() { results_.clear(), shown_.reset(), dirty_ = true; }

  private:
    void toolbar(const Workspace& workspace);
    void grid(Workspace& workspace, float width);
    void details(Workspace& workspace);
    void links(const char* title, const editor::AssetIndex& index, const std::vector<std::uint32_t>& assets);

    std::array<char, 128> query_{};
    unsigned kinds_ = editor::kAllAssetKinds;
    editor::AssetFrom from_ = editor::AssetFrom::All;
    std::shared_ptr<const editor::AssetIndex> shown_; // what results_ indexes
    std::vector<std::uint32_t> results_;
    std::string selected_; // a path, so that it survives a new index
    std::string open_map_;
    std::string place_;
    std::string edit_;
    std::string reimport_;
    std::string rename_;
    std::string import_loaded_;
    codec::gltf::ImportSettings import_settings_;
    std::string import_status_;
    bool dirty_ = true;
    bool scroll_to_selected_ = false;
    double search_ms_ = 0;
};

} // namespace oe::editor_app
