#pragma once
// Falling rain and snow, without a GPU (docs/presentation.md "Weather", docs/graphics-plan.md
// stages 3 and 4).
//
// Like the fire particles, drops and flakes are stateless: the vertex shader computes each one
// from its cell, its index and the time (shaders/precip.vert), so nothing is spawned, stored or
// read back.
//
// **World-stable.** The world is tiled in square cells of a constant size (16 m). A cell
// gives its particles from a hash of (cell x, cell y, index): a particle's place never depends on
// the camera. Panning, turning and zooming only change which cells around the focus are drawn
// and how far out they fade, never where a particle is. Only time and the wind move them: every
// particle moves with the wind's displacement and wraps inside its own cell (in z, between the
// cell's bottom and top). The displacement is accumulated frame by frame (PrecipState), so a
// changing wind bends the motion instead of jumping the whole field.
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
    double time = 0;              // seconds: the game's or the frame clock, never the camera's
    Vec3 focus;                   // the ground point the camera looks at
    // Fixed lamps (render::LampMap) that may glow in the drops, and how much of them shows now
    // (0 by day). Lights of the frame (fires, spots) are taken from the frame itself.
    std::span<const LampGpu> lamps;
    float lamp_strength = 0;
    std::uint32_t screen_height = 720; // pixels of the picture, for the size of a pixel in the world
};

// One visible cell of the grid, as precip.vert reads it. Its particles are the instances
// `first` to `first + ceil(count) - 1`; `count` is the particles in the cell, fractional (thinned with
// the distance from the eye): particle j of the cell shows with min(1, count - j).
struct PrecipCell {
    float x = 0, y = 0; // the cell's numbers (whole): its corner is at (x, y) * cell_size
    float first = 0;    // first instance (exact: below 2^24)
    float count = 0;
};
static_assert(sizeof(PrecipCell) == 16);

inline constexpr std::int32_t kPrecipCellRadius = 6; // cells drawn each side of the focus' cell (8 m cells: 48 m)
inline constexpr std::uint32_t kPrecipMaxCells = (2 * kPrecipCellRadius + 1) * (2 * kPrecipCellRadius + 1);

// What carries over from frame to frame: how far the wind has moved the particles.
struct PrecipState {
    bool started = false;
    double last_time = 0;
    double rain[3] = {}, snow[3] = {}; // displacement, wrapped into one cell (x, y) and its height (z)
};

// Everything the renderer uploads for the shaders.
struct PrecipFrame {
    // Instances to draw: the particles of the visible cells, which are the only ones drawn (cells
    // outside the view frustum or the fade are left out on the CPU, and far cells are thinned).
    // `*_count` is intensity * density * max_particles: the particles per 65536 cubic metres of
    // air (65536 = one flake a cubic metre, heavy snow at Ultra); `*_per_cell` is that in one
    // cell (a cell is 8 x 8 m and 24 m high), fractional, before culling and thinning.
    std::uint32_t rain_instances = 0, snow_instances = 0, splash_instances = 0;
    float rain_count = 0, snow_count = 0;
    // Splashes: a world grid of `kSplashCellsPerSide` squared cells of `splash_cell` units around the
    // focus, `kSplashSlots` each; a slot shows a splash in a given cycle with `splash_chance`. Where
    // a splash is follows from its cell, slot and cycle, never from the camera.
    float splash_cell = 0, splash_chance = 0;
    std::uint32_t splash_side = 0; // cells each side
    // Detailed rain (PrecipitationSettings::detailed_rain): the shaders' better look, with its own
    // numbers of drops and splashes, sizes and opacities.
    bool detailed = false;
    // How much the far pass adds two bands nearer than 30 m, 0..1: while the eye is far from the box
    // of the near particles, whose drops would fill them.
    float near_bands = 0;
    float rain_per_cell = 0, snow_per_cell = 0;
    std::array<PrecipCell, kPrecipMaxCells> rain_cells{}, snow_cells{};
    std::uint32_t rain_cell_count = 0, snow_cell_count = 0; // visible cells, in the lists above

    // The grid: cells of `cell_size` units, `2 * kPrecipCellRadius + 1` of them each side of the
    // focus' cell (grid_x, grid_y: the first). The cells' particles live between `box_bottom` and
    // `box_bottom + box_height`.
    std::int32_t grid_x = 0, grid_y = 0;
    float cell_size = 0, box_bottom = 0, box_height = 0;
    Vec3 focus;
    // Particles fade out from `fade_start` to `fade_end` units (on the ground) from the focus.
    float fade_start = 0, fade_end = 0;
    // How far the wind has moved the particles in a cell (see PrecipState).
    Vec3 rain_phase, snow_phase;
    Vec3 rain_velocity, snow_velocity; // units per second, falling and wind-driven
    float streak_seconds = 0.05f;     // a rain streak is its velocity times this long
    float rain_width = 0.9f;          // half width of a streak (units)
    float snow_size = 1.4f;           // mean radius of a flake (units): a 2.5 to 6 cm aggregate; on screen 1.4 to 12 px across
    float splash_size = 7;            // radius of a splash at its biggest (units): about 11 cm, a small crown
    float splash_seconds = 0.3f;      // life of a splash; divides 600
    float time = 0;                   // seconds, wrapped (precip.vert uses whole-number frequencies of 600 s)
    float rain_alpha = 0.32f;         // opacity of a streak
    float snow_alpha = 0.9f;
    float splash_alpha = 0.5f;        // splashes are barely there: a hint of the rain hitting the ground
    // Nearer than `near_start` units to the eye a particle is gone, fully there from `near_end`
    // (no huge discs or streaks in front of the lens): 1.5 m to 3 m.
    float near_start = 1.5f * 65.0f, near_end = 3.0f * 65.0f;

    // Light for the drops, from the frame at the moment of building it.
    Vec3 sun_direction{-0.4f, -0.3f, -0.85f};
    Vec3 sun_color{1.35f, 1.3f, 1.2f};
    Vec3 ambient{0.26f, 0.29f, 0.34f};
    std::array<PrecipLight, kPrecipLights> lights{};
    std::uint32_t light_count = 0;

    // A flake that would cover at least this many pixels across shows a snowflake's shape (the
    // atlas of render/snowflakes.hpp); smaller ones are soft dots.
    float shape_pixels = 6.0f;

    // Size of a pixel in the world: per_depth * distance + constant (the constant is for
    // orthographic views). Streaks and flakes are never thinner than a pixel.
    float pixel_per_depth = 0, pixel_constant = 0;
    // Rain: the cells nearer than `thin_near` to the eye (units) keep all their particles, farther
    // ones are thinned in proportion to the distance, down to `thin_least` of them.
    float thin_near = 45.0f * 65.0f, thin_least = 0.3f;
    // Snow: flakes are small, so the share kept falls with the square of the distance (a far
    // flake is a sub-pixel dot): the screen holds about the same number of flakes per ring of
    // distance beyond `snow_thin_near`, down to `snow_thin_least`.
    float snow_thin_near = 10.0f * 65.0f, snow_thin_least = 0.04f;
    bool orthographic = false;

    // Far rain and snow (precip_far.frag): how many depth bands, and how much of each falls (0..1,
    // already times the density). Drawn even when no near cell is in view.
    std::uint32_t far_layers = 0;
    float rain_level = 0, snow_level = 0;

    bool active() const {
        return rain_instances > 0 || snow_instances > 0 || (far_layers > 0 && (rain_level > 0 || snow_level > 0));
    }
};

// The grid and the speeds (metres; written here so the docs have one place).
inline constexpr float kPrecipCellMetres = 8.0f;    // a cell's side
inline constexpr float kPrecipHeightMetres = 24.0f; // from the bottom of the box
inline constexpr float kPrecipBelowMetres = 6.0f;   // the box reaches this far under the (rounded) focus height
inline constexpr float kPrecipBottomStepMetres = 8.0f; // the bottom moves in steps of this
inline constexpr float kPrecipVolumeUnit = 65536.0f;   // m^3 per `max_particles` unit: 65536 = 1 per m^3
inline constexpr float kRainVolumeShare = 0.25f;       // rain drops a cubic metre, in snow flakes' terms
inline constexpr float kRainFallSpeed = 9.0f;       // m/s
inline constexpr float kSnowFallSpeed = 1.2f;       // m/s
inline constexpr float kRainWindShare = 0.6f;       // of the wind speed; the angle is capped below
inline constexpr float kSnowWindShare = 0.85f;
inline constexpr float kSplashCellMetres = 3.0f;      // splash grid cell side
inline constexpr std::uint32_t kSplashCellsPerSide = 17; // 51 m across around the focus
inline constexpr std::uint32_t kSplashSlots = 8;      // per cell
inline constexpr float kSplashChance = 0.8f;          // a slot's chance of a splash per cycle, in full rain
// Detailed rain: more and finer drops, and splashes in smaller cells over a wider square.
inline constexpr float kDetailedRainShare = 1.3f;       // rain drops a cubic metre, in snow flakes' terms
inline constexpr float kDetailedStreakSeconds = 0.035f; // the shutter: 1/30 s
inline constexpr float kDetailedRainWidth =
    0.16f; // half width of a middling drop's streak (units): 5 mm across
// The cell grows with the eye's distance, in steps: the same number of splashes covers what is seen, close
// together near by. A step only deals the splashes anew, and they live a fifth of a second.
inline constexpr float kDetailedSplashCellMetres[] = {1.0f, 1.5f, 2.0f, 3.0f};
inline constexpr float kDetailedSplashCellReach[] = {22.0f, 35.0f, 55.0f}; // metres from the eye to the focus
inline constexpr std::uint32_t kDetailedSplashCellsPerSide = 33;           // 33 to 99 m across
inline constexpr std::uint32_t kDetailedSplashSlots = 24; // per cell at `max_particles` of High
inline constexpr float kDetailedSplashSeconds = 0.2f;     // divides 600
inline constexpr float kDetailedSplashSize = 11.0f; // how high the spray of a big drop reaches (units): 17 cm
inline constexpr float kMaxRainSlant = 0.8f;        // horizontal speed / fall speed
inline constexpr float kMaxSnowDrift = 6.0f;        // m/s

// Builds the frame. `frame` supplies the eye, the projection, the sun and the lights; `state`
// is kept by the caller between frames (it moves with the clock, never with the camera). Returns
// an empty frame when the settings are off or nothing falls.
PrecipFrame build_precip_frame(const PrecipitationSettings& settings, const PrecipitationInput& input,
                               const FrameParams& frame, PrecipState& state);

} // namespace oe::render
