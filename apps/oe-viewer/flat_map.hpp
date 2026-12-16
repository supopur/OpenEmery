// The viewer's reading of a map: the same as the server's (oe/server/map_source.hpp).
#pragma once

#include "assets.hpp"

#include "oe/core/result.hpp"
#include "oe/model/map.hpp"
#include "oe/server/map_source.hpp"

#include <string>

namespace oe::viewer {

using server::is_flat_map;

// The map at `path` in the loader's files, or the flat one.
inline Result<model::Map> read_map(AssetLoader& loader, const std::string& path) {
    return server::read_map(loader.vfs(), path);
}

} // namespace oe::viewer
