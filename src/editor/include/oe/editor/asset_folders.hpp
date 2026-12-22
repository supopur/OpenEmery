#pragma once
// The folders of an asset index, for browsing by folder: the game's and the mods' together, by
// name without case, holding only what the kind and origin filters let through.

#include "oe/editor/asset_index.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace oe::editor {

struct AssetFolder {
    std::string name; // "" for the root; a mod's spelling wins over the game's
    std::string path; // "Prototypes/Vehicles"
    std::uint32_t parent = 0;
    std::vector<std::uint32_t> folders; // by name
    std::vector<std::uint32_t> assets;  // indexes into the AssetIndex, by name
    std::size_t total = 0;              // assets in it and below
    bool mod = false;                   // something of a mod is in it or below
};

class AssetFolders {
  public:
    void build(const AssetIndex& index, unsigned kinds, AssetFrom from);
    // Never empty once built: the first is the root.
    const std::vector<AssetFolder>& folders() const { return folders_; }
    // The folder with this path, without case; else the nearest one above it that is there.
    std::uint32_t find(std::string_view path) const;

  private:
    std::vector<AssetFolder> folders_{AssetFolder{}};
};

} // namespace oe::editor
