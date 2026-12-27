#pragma once
#include "oe/model/map.hpp"
#include "oe/vfs/vfs.hpp"

#include <string>

namespace oe::tool {

// Writes a native map of nx x ny copies of the legacy map `map` into the empty folder `out`.
// `own_tiles` gives each chunk its own floor picture, as a real map of that size would have.
// `models`: a mod folder that gets each copy's own prototypes, models and textures (the same data under
// other names; hard links where the disk allows), for a map with more models than memory. Empty: shared.
int map_tile(const vfs::Vfs& vfs, const std::string& map, const std::string& out, std::uint32_t nx,
             std::uint32_t ny, bool own_tiles, const std::string& models = {});

} // namespace oe::tool
