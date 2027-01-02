#pragma once
// Where the map's water and building roofs are, for the ground weather (docs/presentation.md
// "Weather on surfaces"): the terrain under a river or lake must not turn white in snow or wet in
// rain (while a bridge above the water surface keeps both), and ground under a building roof stays
// dry and snow-free. Built from the map's area grid, liquid polygons and placed building meshes.

#include "oe/core/math.hpp"
#include "oe/model/map.hpp"
#include "oe/render/mesh.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace oe::render {

struct WaterMask {
    std::uint32_t width = 0, height = 0;
    float origin_x = 0, origin_y = 0;  // world units, the terrain's low corner
    float size_x = 0, size_y = 0;      // world units covered
    std::vector<std::uint8_t> bytes;   // R: 255 water, 0 land; row 0 at the low Y edge
    std::vector<std::uint8_t> water_z; // G: water surface height in [z_min, z_min + z_span]
    std::vector<std::uint8_t> shelter; // B: 255 under a building roof, 0 outdoors
    float z_min = 0, z_span = 0;       // world Z range for `water_z` (z_span > 0: height-aware)
};

// The area grid's value for water (docs/formats/e4m.md "Area grid").
inline constexpr std::uint8_t kAreaGridWater = 253;

// Minimum side of the mask in texels (512 gives ~0.5 m per texel on a 16k map for building edges).
inline constexpr std::uint32_t kGroundMaskMinSize = 512;

// Null when the map has no area grid or no water in it.
std::optional<WaterMask> build_water_mask(const model::Map& map);

// Blank mask (no water, empty shelter) over the terrain's rectangle, for maps without water.
std::optional<WaterMask> make_shelter_mask(const model::Heightfield& terrain);

// Marks the 2D XY projection of `mesh`'s opaque triangles transformed by `world` in `mask.shelter`.
void stamp_shelter_mesh(WaterMask& mask, const RenderMesh& mesh, const Mat4& world);

} // namespace oe::render
