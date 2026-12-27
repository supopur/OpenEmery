#pragma once
#include "oe/model/map.hpp"
#include "oe/vfs/vfs.hpp"

#include <string>

namespace oe::tool {

// Writes a native map of nx x ny copies of the legacy map `map` into the empty folder `out`.
// `own_tiles` gives each chunk its own floor picture, as a real map of that size would have.
int map_tile(const vfs::Vfs& vfs, const std::string& map, const std::string& out, std::uint32_t nx,
             std::uint32_t ny, bool own_tiles);

} // namespace oe::tool
