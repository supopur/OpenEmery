#pragma once
// The asset browser panel: search and filters, a grid of thumbnails, and what the selected asset
// uses and is used by.

#include "workspace.hpp"

#include "oe/editor/asset_index.hpp"

#include <array>
#include <string>
#include <vector>

namespace oe::editor_app {

class AssetBrowser {
  public:
    // The panel's content, inside its window.
    void draw(Workspace* workspace);
    void set_query(const std::string& query);
    void set_kinds(unsigned mask) { kinds_ = mask, dirty_ = true; }
    void select(std::string path) { selected_ = std::move(path), scroll_to_selected_ = true; }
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
    bool dirty_ = true;
    bool scroll_to_selected_ = false;
    double search_ms_ = 0;
};

} // namespace oe::editor_app
