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
//  * The ripples: discs that touch no other, 512 x 512 RGBA8, tiling every kRipplePeriod units. A
//    disc is the water one drop stirs: R how far in, 0 at the edge to 1 in the middle, G, B the way
//    out (x, y; 0..255 is -1..1), A when in the cycle the drop falls. The shader runs the rings from
//    these and the time, so they move smoothly; a flipbook of 16 frames did not.
//
// The constants are mirrored in src/drivers/shaders/lighting.glsl (`weather_noise_at`, `ripple_slope`).

#include <cstdint>
#include <vector>

namespace oe::render {

inline constexpr std::uint32_t kWeatherNoiseSize = 256;
inline constexpr float kWeatherNoisePeriod = 2560.0f; // world units one tile covers

inline constexpr std::uint32_t kRippleTextureSize = 512;
inline constexpr float kRipplePeriod = 160.0f; // world units one tile covers, at the first layer's scale
inline constexpr float kRippleMaxRadius = 0.062f,
                       kRippleMinRadius = 0.024f; // of a disc, in tiles: 15 to 6 cm

// RGBA8, kWeatherNoiseSize squared, row 0 first.
std::vector<std::uint8_t> make_weather_noise();

// RGBA8, kRippleTextureSize squared, row 0 first.
std::vector<std::uint8_t> make_ripple_rings();

} // namespace oe::render
