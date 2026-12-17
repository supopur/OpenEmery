#pragma once
// Two small textures made on the CPU at start-up for the ground weather (docs/presentation.md
// "Weather on surfaces", "Cost"). They replace the procedural noise and the procedural rain ripples
// that the pixel shader used to compute, which cost about 2.5 ms of a 17 ms frame at Ultra
// (D-120 follow-up): one texture fetch instead of five value noises and two ripple layers.
//
//  * The noise: 256 x 256 RGBA8, tiling every kWeatherNoisePeriod world units (xy), one scale per
//    channel, each channel about 0..1 with mean 0.5 like the value noise it replaces:
//      R patchy drying, ~100 units      G puddle shape, 0.7 x 233 units + 0.3 x 50 units
//      B snow edge, 0.6 x 40 units + 0.4 x 25 units     A width of the lamps' images, ~32 units
//  * The ripples: a flipbook of rain rings, 16 frames of 128 x 128 in a 4 x 4 atlas (512 x 512
//    RGBA8). A frame is a tile of 4 x 4 cells, kRippleCellUnits world units each; a cell holds one
//    drop at its own phase. R, G: the slope the rings add (x, y; 0..255 is -1..1), B: the cell's
//    chance threshold (a cell shows its drop while threshold < 0.25 + 0.7 x rain), A: 255. The
//    rings stay inside their cell, so frames and tiles do not bleed into each other.
//
// The constants are mirrored in src/drivers/shaders/lighting.glsl (`weather_noise_at`, `ripples`).

#include <cstdint>
#include <vector>

namespace oe::render {

inline constexpr std::uint32_t kWeatherNoiseSize = 256;
inline constexpr float kWeatherNoisePeriod = 2560.0f; // world units one tile covers

inline constexpr std::uint32_t kRippleFrameSize = 128; // texels per frame side
inline constexpr std::uint32_t kRippleCells = 4;       // cells per frame side
inline constexpr std::uint32_t kRippleFramesPerSide = 4;
inline constexpr std::uint32_t kRippleFrames = kRippleFramesPerSide * kRippleFramesPerSide;
inline constexpr std::uint32_t kRippleAtlasSize = kRippleFrameSize * kRippleFramesPerSide;
inline constexpr float kRippleCellUnits = 40.0f; // world units of one cell; a frame covers 160

// RGBA8, kWeatherNoiseSize squared, row 0 first.
std::vector<std::uint8_t> make_weather_noise();

// RGBA8, kRippleAtlasSize squared, row 0 first; frame f at column f % 4, row f / 4.
std::vector<std::uint8_t> make_ripple_flipbook();

} // namespace oe::render
