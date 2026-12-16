#include "oe/server/map_source.hpp"

#include "oe/codec/legacy/e4m.hpp"

#include <algorithm>

namespace oe::server {

bool is_flat_map(std::string_view path) {
    return path == "flat";
}

model::Map flat_map() {
    model::Map map;
    map.terrain.width = map.terrain.height = 65;
    map.terrain.spacing = 200;
    map.terrain.origin = {-6400, -6400};
    map.terrain.heights.assign(65 * 65, 0.0f);
    map.start_time = 12 * 3600;
    return map;
}

Result<model::Map> read_map(const vfs::Vfs& vfs, const std::string& path) {
    if (is_flat_map(path)) {
        return flat_map();
    }
    const auto data = vfs.read(path);
    if (!data) {
        return make_error(path + ": not found");
    }
    return codec::legacy::read_e4m(*data);
}

std::array<float, 4> playable_bounds(const model::Map& map) {
    const auto& t = map.terrain;
    std::array<float, 4> bounds{
        t.origin.x, t.origin.y,
        t.origin.x + static_cast<float>(std::max<std::uint32_t>(t.width, 2) - 1) * t.spacing,
        t.origin.y + static_cast<float>(std::max<std::uint32_t>(t.height, 2) - 1) * t.spacing};
    if (!map.boundaries.empty() && map.boundaries.front().points.size() >= 3) {
        bounds = {1e30f, 1e30f, -1e30f, -1e30f};
        for (const auto& p : map.boundaries.front().points) {
            bounds[0] = std::min(bounds[0], p.x);
            bounds[1] = std::min(bounds[1], p.y);
            bounds[2] = std::max(bounds[2], p.x);
            bounds[3] = std::max(bounds[3], p.y);
        }
    }
    if (!(bounds[2] > bounds[0]) || !(bounds[3] > bounds[1])) {
        bounds = {-16384, -16384, 16384, 16384};
    }
    return bounds;
}

} // namespace oe::server
