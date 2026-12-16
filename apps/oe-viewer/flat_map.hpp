// "flat" instead of a map file: empty flat ground, for trying units, hoses and orders.
#pragma once

#include "assets.hpp"

#include "oe/codec/legacy/e4m.hpp"
#include "oe/core/result.hpp"
#include "oe/model/map.hpp"

#include <string>
#include <string_view>

namespace oe::viewer {

inline bool is_flat_map(std::string_view path) {
    return path == "flat";
}

inline model::Map flat_map() {
    model::Map map;
    map.terrain.width = map.terrain.height = 65;
    map.terrain.spacing = 200;
    map.terrain.origin = {-6400, -6400};
    map.terrain.heights.assign(65 * 65, 0.0f);
    map.start_time = 12 * 3600;
    return map;
}

// The map at `path` in the loader's files, or the flat one.
inline Result<model::Map> read_map(AssetLoader& loader, const std::string& path) {
    if (is_flat_map(path)) {
        return flat_map();
    }
    const auto data = loader.read(path);
    if (!data) {
        return make_error("not found");
    }
    return codec::legacy::read_e4m(*data);
}

} // namespace oe::viewer
