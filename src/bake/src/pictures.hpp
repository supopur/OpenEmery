#pragma once
// The pictures of maps that the game's menus show of a mod (docs/modding/packaging.md "Pictures").

#include "oe/model/asset.hpp"
#include "oe/model/map_picture.hpp"
#include "oe/vfs/vfs.hpp"

#include <string>
#include <vector>

namespace oe::bake::detail {

// Those the mod does not bring itself: the main menu's, and those of its own free play and mission maps.
std::vector<model::MapPicture> missing_pictures(const vfs::Vfs& files, const vfs::Mount& mod,
                                                const model::ModInfo& info);

// What mod.toml names and is not there.
std::vector<std::string> check_mod_info(const vfs::Vfs& files, const model::ModInfo& info);

} // namespace oe::bake::detail
