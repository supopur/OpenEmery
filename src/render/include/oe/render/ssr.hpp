#pragma once
// Screen-space reflections (graphics plan stage 5, D-125): the settings of the pass. The pass itself
// is in src/drivers (gpu_ssr.cpp, shaders ssr_*.frag): a Hi-Z pyramid of the scene's depth, a trace at
// a fraction of the frame's size, a short history of the reflection buffer only (never of the shown
// picture: no TAA, D-120), and a composite that adds the result to the lit scene before tone mapping.
// Where a ray finds nothing the reflection is the sky colour, and the analytic reflections the mesh
// shaders already put in the lit colour stay: nothing turns black.

#include <cstdint>
#include <optional>
#include <string_view>

namespace oe::render {

// The user's choice (render::ReflectionSettings::quality): resolution and trace steps.
enum class SsrQuality : std::uint8_t { Off, Low, Medium, High };

const char* to_string(SsrQuality quality);
std::optional<SsrQuality> parse_ssr_quality(std::string_view text); // "off", "low", "medium", "high"

// The surface kinds that may reflect (render::ReflectionSettings has one flag each). The mesh shaders
// write a reflectance only for the kinds that are set (lighting block `reflect_flags.x`); the pass
// itself does not know them.
enum SsrSurface : std::uint32_t {
    kSsrWetGround = 1,
    kSsrWater = 2,
    kSsrGlass = 4,
    kSsrCarPaint = 8,
    kSsrAllSurfaces = 15,
};

inline constexpr std::uint32_t kSsrMaxHizLevels = 5; // the trace shader has this many pyramid samplers

struct ReflectionSettings; // render/graphics_settings.hpp

// What the passes read each frame. Changing it needs no new pipeline.
struct SsrParams {
    bool enabled = false;
    std::uint32_t divide = 2;         // the trace is the frame divided by this: 1, 2 or 4
    std::uint32_t max_steps = 32;     // Hi-Z iterations per ray
    std::uint32_t hiz_levels = 5;     // 1..kSsrMaxHizLevels (the pass also limits it by the trace's size)
    float max_distance = 6000;        // world units a ray travels at most (62.5 units are one metre)
    float thickness = 40;             // world units: how far behind a surface a ray still counts as a hit
    float thickness_relative = 0.02f; // plus this share of the surface's depth
    float history = 0.8f;             // weight of the earlier frame at most, 0..0.95; only the reflection buffer
    float strength = 1.0f;            // multiplies the reflection's weight
    float max_radiance = 24.0f;       // reflected light is clamped to this (bright lamps and fire)
    float roughness_cutoff = 0.85f;   // rougher surfaces do not reflect
    float edge_fade = 0.12f;          // share of the frame's size over which hits fade towards the edges
    std::uint32_t surfaces = kSsrAllSurfaces; // SsrSurface bits
    // Debug, off by default: the reflection target is not read; normals are rebuilt from the distance and
    // every up-facing surface counts as wet ground by the frame's `wetness`
    // (oe-viewer --ssr-depth-only, with --wet 1).
    bool depth_only = false;
};

// The values of a quality (Off: disabled), for the surfaces given.
SsrParams ssr_params(SsrQuality quality, std::uint32_t surfaces = kSsrAllSurfaces);
// From the user's settings: the quality and the per-surface flags.
SsrParams ssr_params(const ReflectionSettings& settings);

struct SsrSize {
    std::uint32_t width = 1, height = 1; // of the trace's texture and of the Hi-Z pyramid's first level
    std::uint32_t levels = 1;            // pyramid levels in use, 1..kSsrMaxHizLevels
};
// Sizes for a frame of width x height; never zero.
SsrSize ssr_size(const SsrParams& params, std::uint32_t frame_width, std::uint32_t frame_height);
// Size of a pyramid level (0 is the trace's size): halved and rounded up, at least 1.
std::uint32_t ssr_level_size(std::uint32_t level0, std::uint32_t level);

} // namespace oe::render
