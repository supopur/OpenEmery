#pragma once
// Pictures of maps for the menus: drawn by the game when it needs them, or shipped in a baked mod.

#include <cstdint>
#include <string>

namespace oe::model {

enum class MapView : std::uint8_t {
    Night, // the map's first view, behind the main menu
    Day,   // the same by day, for a mission
    Top,   // the whole map from above, for free play
};

struct MapPicture {
    std::string map; // a game path
    MapView view = MapView::Night;
    bool operator==(const MapPicture&) const = default;
};

} // namespace oe::model
