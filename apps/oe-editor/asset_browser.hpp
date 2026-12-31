#pragma once
// The asset browser panel: browsing by folder (default) or searching everything, a grid of
// thumbnails, and what the selected asset uses and is used by.

#include "new_prototype_dialog.hpp"
#include "workspace.hpp"

#include "oe/codec/gltf/gltf.hpp"
#include "oe/editor/asset_folders.hpp"
#include "oe/editor/asset_index.hpp"

#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace oe::editor_app {

// What the browser asks for about materials.
struct MaterialRequest {
    enum class Kind : std::uint8_t { Open, New, Variant, FromTexture, Import, ImportFolder };
    Kind kind = Kind::Open;
    std::string path; // of the material or texture; New: the folder, "" for Materials
};

class AssetBrowser {
  public:
    // The panel's content, inside its window.
    void draw(Workspace* workspace);
    void set_query(const std::string& query);
    // The pictures' size in text heights. `resize_icons`: +1 larger, -1 smaller, 0 as at first.
    float icon_size() const { return icon_; }
    void set_icon_size(float size);
    void resize_icons(int step);
    // Whether a double click on a prototype places it, instead of opening it.
    void place_on_double_click(bool on) { double_places_ = on; }
    void set_kinds(unsigned mask) { kinds_ = mask, dirty_ = true; }
    void select(std::string path);
    // Kept between runs.
    unsigned kinds() const { return kinds_; }
    editor::AssetFrom from() const { return from_; }
    void set_from(editor::AssetFrom from) { from_ = from, dirty_ = true; }
    const std::string& folder() const { return folder_; }
    void set_folder(std::string path) { folder_ = std::move(path), reveal_ = true; }
    // Folder view or search view.
    bool folder_mode() const { return folder_mode_; }
    void set_folder_mode(bool on) { folder_mode_ = on; }
    // "New", "Copy" or "Variant" asked for since the last call.
    std::optional<NewPrefill> take_new() { return std::exchange(new_, std::nullopt); }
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
    std::optional<MaterialRequest> take_material() { return std::exchange(material_, std::nullopt); }
    // Another workspace: the results are of the old one.
    void reset() { results_.clear(), shown_.reset(), dirty_ = true; }

  private:
    static constexpr float kIconSize = 6;
    void icon_keys();
    void toolbar(const Workspace& workspace);
    void tree(float width);
    void tree_node(std::uint32_t folder);
    void breadcrumb();
    void grid(Workspace& workspace, float width);
    void asset_cell(Workspace& workspace, std::uint32_t at, float picture, float pad);
    void folder_cell(std::uint32_t folder, float picture, float pad);
    void item_menu(const editor::Asset& asset);
    void material_menu_items(); // new and import, for menus of the grid
    void ask_material(MaterialRequest::Kind kind, std::string path = {}) {
        material_ = MaterialRequest{kind, std::move(path)};
    }
    void open_folder(const std::string& path) { folder_ = path, reveal_ = true, selected_.clear(); }
    // "Prototypes/..." of the open folder, or "" outside them.
    std::string prototype_folder() const;
    void details(Workspace& workspace);
    void links(const char* title, const editor::AssetIndex& index, const std::vector<std::uint32_t>& assets);

    std::array<char, 128> query_{};
    float icon_ = kIconSize;
    bool keep_row_ = false; // after a new size: scroll so that the same files stay in view
    float row_share_ = 0;
    bool double_places_ = false;
    unsigned kinds_ = editor::kAllAssetKinds;
    editor::AssetFrom from_ = editor::AssetFrom::All;
    std::shared_ptr<const editor::AssetIndex> shown_; // what results_ indexes
    std::vector<std::uint32_t> results_;
    editor::AssetFolders folders_;
    std::string folder_;          // the open folder of the folder view
    bool folder_mode_ = true;
    bool left_folders_ = false; // the Materials button switched to the flat list
    bool reveal_ = true;          // open the tree down to folder_
    std::optional<NewPrefill> new_;
    std::optional<MaterialRequest> material_;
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
