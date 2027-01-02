#pragma once
// The map a game is played on, as both a server and a view of it read it.

#include "oe/core/result.hpp"
#include "oe/model/map.hpp"
#include "oe/vfs/vfs.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::server {

// "flat" instead of a map file: empty flat ground, for trying units, hoses and orders.
bool is_flat_map(std::string_view path);
model::Map flat_map();
// Checks the same mounted map layers as read_map without decoding any data.
bool map_exists(const vfs::Vfs& vfs, std::string_view path);
// Single-player choices from the visible logical map paths in VFS order (mods first,
// native folders already listed as .oemap).
std::vector<std::string> freeplay_maps(const vfs::Vfs& vfs, std::span<const std::string> maps);
bool is_deluxe_freeplay(std::string_view path);
// The map at `path` in the mounted files, or the flat one.
Result<model::Map> read_map(const vfs::Vfs& vfs, const std::string& path,
                            std::optional<model::TerrainTexture>* floor = nullptr);
// The world rectangle (x0, y0, x1, y1) the game is played in, which the minimap picture
// shows: the bounding box of the map's outer boundary polygon (likely,
// docs/formats/ui-xml.md "Minimap"); without one, the whole terrain.
std::array<float, 4> playable_bounds(const model::Map& map);
// What a map picture with margins shows, as the original's and its mods' are made: a little more than
// playable_bounds, up to the edge of the terrain (docs/formats/ui-xml.md "Minimap area").
std::array<float, 4> padded_picture_bounds(const model::Map& map);

} // namespace oe::server
