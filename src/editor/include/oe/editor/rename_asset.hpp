#pragma once
// Renaming a file of a mod project, keeping the mod's native maps pointing at it. Files of the
// original formats (prototypes, maps, scripts) are never rewritten: those that name it are only
// reported (AssetIndex's used_by).

#include "oe/core/result.hpp"
#include "oe/editor/asset_index.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace oe::editor {

// The mod's files that name the asset and are not rewritten by a rename: its original-format files.
std::vector<std::size_t> rename_leaves(const AssetIndex& index, std::size_t asset);

struct Renamed {
    std::string path;           // of the asset now, in the mod's folder
    std::size_t maps = 0;       // native maps rewritten
    std::size_t references = 0; // replaced in them
};

// Gives `asset` of `index` (a mod file in `mod_folder`: a prototype, model, texture or sound) the
// name `name`, without folders or extension, in the same folder. A prototype takes its light file
// with it. Every native map of the mod is read and written again first, so an error then changes
// nothing. No native map of the mod may be open with unsaved changes.
Result<Renamed> rename_asset(const std::filesystem::path& mod_folder, const AssetIndex& index,
                             std::size_t asset, std::string_view name);

} // namespace oe::editor
