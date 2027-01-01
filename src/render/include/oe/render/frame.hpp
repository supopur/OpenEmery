#pragma once
// Everything a renderer needs for one frame besides the geometry: camera, lights,
// ambient light, fog and exposure. Colors and intensities are linear (not sRGB);
// the renderer works in high dynamic range and tone-maps at the end.

#include "oe/core/math.hpp"
#include "oe/render/emergency_shadows.hpp"
#include "oe/render/ground_weather.hpp"
#include "oe/render/hero_lights.hpp"
#include "oe/render/lamps.hpp"
#include "oe/render/look_frame.hpp"
#include "oe/render/sky.hpp"
#include "oe/render/smaa.hpp"
#include "oe/render/ssr.hpp"

#include <array>
#include <cstdint>

namespace oe::render {

inline constexpr std::uint32_t kMaxLights =
    16; // per frame (sun, fire lights, ...), until lights are clustered

struct RippleGrid; // oe/render/water_ripples.hpp
struct ParticleFrame; // oe/render/fire.hpp
struct UiDrawList;    // oe/render/ui.hpp
struct LightFrame;    // oe/render/lights.hpp
struct PrecipFrame;   // oe/render/precipitation.hpp
struct TargetHighlightFrame; // oe/render/target_highlight.hpp
struct LensFrame;     // oe/render/shot.hpp

struct Light {
    enum class Type : std::uint8_t { Directional, Point, Spot };
    Type type = Type::Directional;
    Vec3 position;            // point and spot lights
    Vec3 direction{0, 0, -1}; // direction the light travels (directional and spot)
    Vec3 color{1, 1, 1};      // linear color times intensity
    float range = 1000;       // point and spot: distance where the light ends
    float cone_cos = 0.7f;    // spot: cosine of the half angle of the cone
};

// Where fire has charred things (docs/presentation.md "Fire"): a soft patch of soot and char
// around a point, drawn on the surfaces of instances whose `burn` is above 0 (InstanceSet::set_burn
// switches an instance on, the sources say where). `amount` 0..1 how burnt the patch is, `heat`
// 0..1 how hot it is now (embers glow along its edge while it burns).
struct CharSource {
    Vec3 position;
    float radius = 0;
    float amount = 0;
    float heat = 0;
};
inline constexpr std::uint32_t kMaxCharSources = 32;

// An opening of a burning room (a window or door found on the facade): while the room burns its
// glass glows from the fire inside, and the facade above it takes a plume-shaped soot stain that
// grows with how long flames came out of it. Drawn on instances whose `burn` is above 0.
struct FireVent {
    Vec3 center;          // middle of the opening, on the facade
    Vec3 normal;          // out of the building (horizontal, unit)
    float half_width = 0; // along the facade
    float half_height = 0;
    float glow = 0; // 0..1: how bright the fire inside is now
    float soot = 0; // 0..1: how black the facade above it is
};
inline constexpr std::uint32_t kMaxFireVents = 64;

// The time-of-day light (render/daylight.hpp): linear irradiance at these sun facings.
inline constexpr std::uint32_t kDaylightColumns = 8;
using DaylightColumns = std::array<Vec3, kDaylightColumns>;

struct FrameParams {
    Mat4 view;
    Mat4 projection;
    Vec3 eye;
    // A sun by default; the light list is the one place lights come from.
    std::array<Light, kMaxLights> lights{
        Light{Light::Type::Directional, {}, {-0.4f, -0.3f, -0.85f}, {1.35f, 1.30f, 1.20f}, 0, 0}};
    std::uint32_t light_count = 1;
    Vec3 sky_ambient{0.26f, 0.29f, 0.34f};    // ambient light from above
    Vec3 ground_ambient{0.13f, 0.12f, 0.11f}; // ambient light from below
    Vec3 background{0.17f, 0.30f, 0.52f};     // clear color, also the fog color
    float overcast = 0;                       // 0 clear .. 1 a grey sky (rain, storm): the sky seen in
                                              // wet ground and puddles loses its blue (storm.hpp)
    float fog_start = 1e30f;                  // world units from the eye; fog off by default
    float fog_end = 1e31f;
    float exposure = 1;
    // The better look's extras (docs/presentation.md "Lights"), 0: off.
    float bloom = 0;               // bright lamps, coronas and fire bleed light; 1 as designed
    float wetness = 0;             // rain on the ground: lamps streak on it, 0..1 (everywhere, unless
                                   // `ground` carries the grid)
    float fog = 0;                 // light scattered in fog and rain: halos and cones; 1 a light mist
    float headlight_fog = 0; // headlights as fog lamps, 0..1 (headlight_fog() in light_shapes.hpp)
    // How many of this picture's pixels stand for one of the picture it must look like: what is measured in
    // pixels (bloom, grain, sharpening) grows by it. Photo mode and Studio set it.
    float detail_scale = 1;
    std::uint8_t bloom_levels = 6; // quality: halved textures of the bloom, 1..6
    std::uint8_t fog_divide = 8;   // quality: the fog's pass is the frame divided by this
    double time = 0;               // seconds; animates water
    // When on, surfaces take their sun and ambient light from `daylight` (lights[0] still gives the
    // sun's direction and shadows).
    // What shiny materials (Material::reflective) reflect, seen as on a mirrored ball; a texture
    // of display values from the renderer. 0xffffffff: nothing.
    std::uint32_t reflection_texture = 0xffffffff;
    std::uint32_t burn_texture = 0xffffffff;
    bool daylight_on = false;
    DaylightColumns daylight{};
    std::array<CharSource, kMaxCharSources> char_sources{};
    std::uint32_t char_count = 0;
    std::array<FireVent, kMaxFireVents> fire_vents{};
    std::uint32_t fire_vent_count = 0;
    // What else is drawn (oe-viewer --water, --decals): water surfaces (Shading::Water)
    // at this quality, overlays (AlphaMode::Blend) or not.
    std::uint8_t water_quality = 2; // 0 off, 1 low, 2 high (render::WaterQuality)
    const RippleGrid* ripples = nullptr; // live until the draw returns
    bool overlays = true;
    // Fire, smoke and explosion particles (render::FireEffects), drawn after the
    // scene; null draws none. Must stay alive until the draw call returns.
    const ParticleFrame* particles = nullptr;
    // Falling rain and snow with their splashes (render::build_precip_frame), drawn after the
    // particles and before the bloom; null or empty draws none. Must stay alive until the draw
    // call returns.
    const PrecipFrame* precipitation = nullptr;
    // Lights of vehicles and objects (render::LightFrameBuilder): coronas, lit
    // polygons and radiation quads; null draws none. Must stay alive until the
    // draw call returns.
    const LightFrame* object_lights = nullptr;
    const LampFrame* lamps = nullptr; // the fixed lamps baked into the map (render/lamps.hpp)
    const HeroFrame* hero = nullptr;  // the lights with real shadows (render/hero_lights.hpp)
    // Shadows of vehicles' emergency lamps to draw this frame (render/emergency_shadows.hpp).
    const EmergencyShadowFrame* vehicle_shadows = nullptr;
    // SMAA 1x on the tone-mapped picture (render/smaa.hpp), before the interface; off by default.
    SmaaParams smaa;
    // Screen-space reflections on the lit scene before tone mapping (render/ssr.hpp); off by default.
    SsrParams ssr;
    // Camera-space lighting, reprojected from the last completed update.
    std::uint32_t ray_texture = 0xffffffff;
    Mat4 ray_projection{};
    std::array<Vec4, kRayVehicles> ray_links{}; // rank -> captured tile, motion fade
    bool photographic = false;
    // Light and colour of a mod's look (render/look.hpp), applied by the tone mapping; off by default.
    LookFrame look;
    // The sky behind the scene and in what mirrors it (render/sky.hpp); off: `background` and a gradient.
    SkyFrame sky;
    bool ray_ao = false;
    std::uint32_t ray_debug = 0; // 1 visibility, 2 reflection, 3 diffuse bounce, 4 emergency transfer
    // Wet ground, puddles, snow and slush from the sim's grids (render/ground_weather.hpp). Its
    // default is dry and clear; `wetness` above is the wet value when it has no grid.
    GroundWeatherFrame ground;
    // The target highlight (render::TargetHighlight, D-131): the picked command's targets, tinted
    // last in the scene pass; null or empty draws none. Must stay alive until the draw call returns.
    const TargetHighlightFrame* targets = nullptr;
    // Photo mode's lens: depth of field, motion blur, flares (render/shot.hpp); null: none, and no
    // cost. Must stay alive until the draw call returns.
    const LensFrame* lens = nullptr;
    // The interface (render::UiDrawList), drawn over the finished, tone-mapped
    // frame in pixels of the target; null draws none. Must stay alive until the
    // draw call returns.
    const UiDrawList* ui = nullptr;
    // The part of the output the picture goes into, pixels; the interface still covers all of it.
    // No width: everywhere.
    struct Part {
        std::uint32_t x = 0, y = 0, width = 0, height = 0;
    } part;
};

} // namespace oe::render
