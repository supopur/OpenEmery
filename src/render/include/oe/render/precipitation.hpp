#pragma once
// Falling rain and snow, without a GPU (docs/presentation.md "Weather", docs/graphics-plan.md
// stages 3 and 4).
//
// Like the fire particles, drops and flakes are stateless: the vertex shader computes each one
// from its index and the time (shaders/precip.vert), so nothing is spawned, stored or read back.
// The particles live in a box that follows the camera's focus; the box is a periodic lattice in
// world space (a drop that leaves one side comes back on the other), so a drop never slides with
// the camera, only the lattice cell around the camera is drawn.
//
// build_precip_frame() is the whole CPU side: it turns the weather (intensities and wind), the
// graphics settings and the frame's lights into one PrecipFrame of numbers for the shaders. A
// frame with nothing falling, or with the setting off, is empty and costs nothing: no draw.
//
// Units: world units; 65 units are a metre (kUnitsPerMetre in lights.hpp). Wind is in m/s.

#include "oe/core/math.hpp"
#include "oe/render/frame.hpp"
#include "oe/render/graphics_settings.hpp"
#include "oe/render/lamps.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace oe::render {

// Lights that make streaks and flakes glow near them (a lamp, a fire): the nearest few.
inline constexpr std::uint32_t kPrecipLights = 8;

// As precip.vert reads it.
struct PrecipLight {
    float position[3] = {};
    float range = 0;
    float color[3] = {}; // linear, times intensity
    float pad = 0;
};
static_assert(sizeof(PrecipLight) == 32);

// What the weather and the camera say for a frame.
struct PrecipitationInput {
    float rain = 0, snow = 0;     // 0..1, from the sim's weather (or --rain, --snow)
    float wind_x = 0, wind_y = 0; // m/s on the ground, towards (sim::WeatherValues)
    double time = 0;              // seconds (any clock that runs on)
    Vec3 focus;                   // the ground point the camera looks at
    // Fixed lamps (render::LampMap) that may glow in the drops, and how much of them shows now
    // (0 by day). Lights of the frame (fires, spots) are taken from the frame itself.
    std::span<const LampGpu> lamps;
    float lamp_strength = 0;
    std::uint32_t screen_height = 720; // pixels of the picture, for the size of a pixel in the world
};

// Everything the renderer uploads for the shaders.
struct PrecipFrame {
    // Instances to draw (one drop or flake or splash each); `*_count` is the same, fractional: an
    // instance i shows with min(1, count - i), so a changing intensity fades particles in and out.
    std::uint32_t rain_instances = 0, snow_instances = 0, splash_instances = 0;
    float rain_count = 0, snow_count = 0, splash_count = 0;

    // The box: its lowest corner and its size; `half_extent` is half its side on the ground.
    Vec3 box_origin, box_size;
    Vec3 focus;
    float half_extent = 0;
    // Where the lattice has moved to by now: velocity * time, kept small (fmod in double).
    Vec3 rain_phase, snow_phase;
    Vec3 rain_velocity, snow_velocity; // units per second, falling and wind-driven
    float streak_seconds = 0.05f;     // a rain streak is its velocity times this long
    float rain_width = 0.9f;          // half width of a streak at full size (units)
    float snow_size = 2.5f;           // radius of a flake (units)
    float splash_size = 14;           // radius of a splash at its biggest (units)
    float splash_seconds = 0.4f;      // life of a splash
    float time = 0;                   // seconds, wrapped (precip.vert uses whole-number frequencies of 600 s)
    float rain_alpha = 0.32f;         // opacity of a streak
    float snow_alpha = 0.9f;
    float splash_alpha = 0.55f;

    // Light for the drops, from the frame at the moment of building it.
    Vec3 sun_direction{-0.4f, -0.3f, -0.85f};
    Vec3 sun_color{1.35f, 1.3f, 1.2f};
    Vec3 ambient{0.26f, 0.29f, 0.34f};
    std::array<PrecipLight, kPrecipLights> lights{};
    std::uint32_t light_count = 0;

    // Size of a pixel in the world: per_depth * distance + constant (the constant is for
    // orthographic views). Streaks and flakes are never thinner than a pixel.
    float pixel_per_depth = 0, pixel_constant = 0;
    bool orthographic = false;

    bool active() const { return rain_instances > 0 || snow_instances > 0; }
};

// Box and speeds, in metres (what the code uses; written here so the docs have one place).
inline constexpr float kRainFallSpeed = 9.0f;      // m/s
inline constexpr float kSnowFallSpeed = 1.2f;      // m/s
inline constexpr float kRainWindShare = 0.6f;      // of the wind speed; the angle is capped below
inline constexpr float kSnowWindShare = 0.85f;
inline constexpr float kSplashShare = 0.2f;        // splashes per drop, at most
inline constexpr float kMaxRainSlant = 0.8f;       // horizontal speed / fall speed
inline constexpr float kMaxSnowDrift = 6.0f;       // m/s

// Builds the frame. `frame` supplies the eye, the projection, the sun and the lights. Returns an
// empty frame when the settings are off or nothing falls.
PrecipFrame build_precip_frame(const PrecipitationSettings& settings, const PrecipitationInput& input,
                               const FrameParams& frame);

} // namespace oe::render
