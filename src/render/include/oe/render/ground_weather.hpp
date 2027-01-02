#pragma once
// What weather does to surfaces, as the renderer gets it (docs/presentation.md "Weather"):
// the sim's wetness and snow grids on a small texture, how the surface settings are set, and the
// slush map of where traffic drove in snow. No GPU here; drivers/ uploads what changed.

#include <cstdint>

namespace oe::render {

// One frame's ground weather. The pointers must stay valid until the draw call returns.
struct GroundWeatherFrame {
    // The weather grids (sim::WeatherGrids): `width` x `height` cells of `cell` world units from
    // (origin_x, origin_y), one byte per cell, 0..255 for 0..1. Null or empty: no grid, the
    // constant values below apply everywhere. The renderer compares them with what it holds and
    // uploads only when a byte changed (the sim renews them every 2 s).
    std::uint32_t width = 0, height = 0;
    float cell = 0;
    float origin_x = 0, origin_y = 0;
    const std::uint8_t* wet = nullptr;
    const std::uint8_t* snow = nullptr;

    // Sparse tyre tracks over the same rectangle.
    const class SlushMap* slush = nullptr;

    // Where the map's water and building roofs are (render/water_mask.hpp): `water_width` x
    // `water_height` bytes over the rectangle from (water_origin_x, water_origin_y) of size
    // (water_size_x, water_size_y). `water` (R): 255 on water; `water_z` (G): surface height in
    // [water_z_min, water_z_min + water_z_span] so bridges above water stay exposed; `water_shelter`
    // (B): 255 on ground under a building roof. Any channel may be null.
    std::uint32_t water_width = 0, water_height = 0;
    float water_origin_x = 0, water_origin_y = 0, water_size_x = 0, water_size_y = 0;
    float water_z_min = 0, water_z_span = 0;
    const std::uint8_t* water = nullptr;
    const std::uint8_t* water_z = nullptr;
    const std::uint8_t* water_shelter = nullptr;

    // Values that replace the grid's: >= 0 everywhere (`--wet`, `--snow-cover`, the editor), < 0
    // read the grid.
    float wet_all = -1;
    float snow_all = -1;
    // Rain falling now, 0..1: puddles show ripples while it is above 0.
    float rain = 0;

    // Settings (render::GroundWeatherSettings) as the viewer applies them:
    bool detailed_rain = false;   // rings in the film on hard ground, softer puddles, walls that run wet
    std::uint8_t wet_quality = 2; // 0 off, 1 darker and glossy, 2 also lamp streaks and ripples
    bool puddles = true;
    bool snow_cover = true; // snow on the ground, roads and roofs of buildings
    bool slush_on = true; // darker tracks where traffic drove (the map above)
};

} // namespace oe::render
