#pragma once
// Where the map's water is, for the ground weather (docs/presentation.md "Weather on surfaces"): the
// terrain under a river or lake must not turn white in snow or wet in rain, because it is seen through
// the water. Made from the map's 256 x 256 area grid (value 253: water) once when the map loads.

#include "oe/model/map.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace oe::render {

struct WaterMask {
    std::uint32_t width = 0, height = 0;
    float origin_x = 0, origin_y = 0; // world units, the terrain's low corner
    float size_x = 0, size_y = 0;     // world units covered
    std::vector<std::uint8_t> bytes;  // 255 water, 0 land; row 0 at the low Y edge
};

// The area grid's value for water (docs/formats/e4m.md "Area grid").
inline constexpr std::uint8_t kAreaGridWater = 253;

// Null when the map has no area grid or no water in it.
std::optional<WaterMask> build_water_mask(const model::Map& map);

} // namespace oe::render
