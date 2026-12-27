#pragma once
// The sky (docs/presentation.md "Sky"): an atmosphere with sun, moon, stars and clouds, or a mod's own
// pictures, for a time of day and a weather. This part works out where the sun stands, how bright and
// what colour everything is, and what the sky does to the light of the frame; the renderer draws it
// into a small map that surfaces mirror and that shows behind the scene (shaders/sky.glsl).
//
// The map holds the sky in units of its own mean brightness, `SkyFrame::strength` turns that into the
// frame's light. A lightning flash or a change of exposure therefore redraws nothing.

#include "oe/core/math.hpp"
#include "oe/model/daylight.hpp"
#include "oe/model/image.hpp"
#include "oe/model/look.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace oe::render {

struct FrameParams;
struct LookMoment;

enum class SkyQuality : std::uint8_t { Off, Low, Medium, High };

inline constexpr std::size_t kSkyVectors = 20; // sky.glsl's SKY_VECTORS

// What the renderer needs of the sky for one frame.
struct SkyFrame {
    bool enabled = false;
    std::uint32_t size = 512; // side of the map
    std::uint32_t steps = 24; // samples through the clouds
    float strength = 0;       // the sky's mean brightness in the frame's light
    float reflection = 1;     // of what surfaces mirror
    // Textures of a mod's pictures (encode_sky_image), mixed by block[13]; 0xffffffff: none.
    std::uint32_t image_from = 0xffffffff, image_to = 0xffffffff;
    std::array<Vec4, kSkyVectors> block{}; // as listed in sky.glsl
};

// A mod's picture of the sky, ready to draw.
struct SkyImage {
    std::uint32_t texture = 0xffffffff;
    Vec3 mean{1, 1, 1}; // its light from above
};

struct SkyInput {
    double seconds = 43200; // after midnight
    model::DayCycle cycle;  // sunrise (night_to) and sunset (night_from), sun_cycle()
    SkyQuality quality = SkyQuality::High;
    const SkyImage* image_from = nullptr; // the pictures of now, null: the drawn sky
    const SkyImage* image_to = nullptr;
    float image_mix = 0;
};

// Which pictures the look names at a moment (virtual paths, empty: the drawn sky) and how far it is from
// the first to the second. Weather is mixed over the time of day.
struct SkyImageMix {
    std::string_view from, to;
    float t = 0;
};
SkyImageMix sky_images_at(const model::Look& look, const LookMoment& moment);

// The sun's height over the horizon in degrees, below 0 at night.
float sun_elevation(double seconds, double sunrise, double sunset, float noon_height);

// The clear sky's light from `dir` with the sun (outside the air, 1) towards `sun`, by single scattering
// with an estimate of the rest. Both are unit vectors, z up. The shader has the same function.
Vec3 clear_sky(const Vec3& dir, const Vec3& sun, float haze);
// How much of the sun's light arrives at a height in km.
Vec3 sun_transmittance(const Vec3& sun, float haze, float height);

// What of the clear sky only depends on the sun and the haze: kept from frame to frame.
struct SkyCache {
    Vec3 sun;
    float haze = -1;
    Vec3 mean, horizon;
};

// Fills frame.sky for the camera and the light the frame has now (after apply_look), makes the
// background and the fog the horizon's colour, and lets the sky colour the light by `sky.light`.
void apply_sky(const model::LookValues& values, FrameParams& frame, const SkyInput& input, SkyCache& cache);

// A panorama (equirectangular, the horizon in the middle row) as the renderer stores it: at most
// 2048 x 1024, square roots of the light in RGB with a shared factor in alpha. `mean` is the light it
// sends down. An empty picture on nonsense input.
model::Image encode_sky_image(const model::FloatImage& image, Vec3& mean);

// Tiling noise the clouds are made of: kCloudNoiseSize cubed, two bytes a texel. The first is spread
// evenly over 0..255, so that a threshold at 1 - c leaves the share c; the second is finer detail.
inline constexpr std::uint32_t kCloudNoiseSize = 64;
std::vector<std::uint8_t> make_cloud_noise();

} // namespace oe::render
