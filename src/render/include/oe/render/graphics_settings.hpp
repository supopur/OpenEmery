#pragma once
// The user's graphics settings (docs/graphics-plan.md section 2, D-120): one plain struct with one
// sub-struct per effect. A quality tier sets every field; the user may then change any single one
// ("Custom"). Graphics are client-only: these settings are saved per user, never in maps or mods,
// and never replicated (D-093). The viewer, the game client and the editor's viewport read it.
//
// Ownership while the graphics plan runs: stage 0a fills in the existing switches, the tiers,
// saving and the debug HUD panel; every later stage owns its own sub-struct and adds its fields
// and tier values there. Add fields, do not rename them: saved files use the field names.

#include "oe/render/combat.hpp"
#include "oe/render/fire.hpp"
#include "oe/render/mesh_lod.hpp"
#include "oe/render/ray_ao.hpp"
#include "oe/render/shadows.hpp"
#include "oe/render/sky.hpp"
#include "oe/render/smaa.hpp"
#include "oe/render/ssr.hpp"
#include "oe/render/water.hpp"

#include "oe/core/result.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::render {

enum class GraphicsTier : std::uint8_t { Low, Medium, High, Ultra };
inline constexpr std::array<GraphicsTier, 4> kGraphicsTiers{GraphicsTier::Low, GraphicsTier::Medium,
                                                            GraphicsTier::High, GraphicsTier::Ultra};

const char* to_string(GraphicsTier tier);
std::optional<GraphicsTier> parse_graphics_tier(std::string_view text); // "low", "medium", ...

// The tier supplies defaults for automatic mesh detail.
constexpr MeshLodThresholds mesh_lod_thresholds(GraphicsTier tier) {
    switch (tier) {
    case GraphicsTier::Low:
        return {64, 128, 4, 48};
    case GraphicsTier::Medium:
        return {40, 80, 3, 32};
    case GraphicsTier::High: return {};
    case GraphicsTier::Ultra:
        return {16, 32, 1, 16};
    }
    return {};
}

// Edges: MSAA in the scene pass, SMAA 1x on the tone-mapped image (stage 1). No TAA (D-120).
// Low uses SMAA alone (msaa_samples = 1); Medium and up use MSAA plus SMAA.
struct AntiAliasingSettings {
    std::uint32_t msaa_samples = 4; // 1, 2, 4 or 8
    // Off, Low, High (render/smaa.hpp); Low and High differ in thresholds and search steps.
    using Smaa = SmaaQuality;
    Smaa smaa = Smaa::High;
};

// The scene's resolution: the strongest lever on a weak GPU. The interface is always at full resolution.
struct ResolutionSettings {
    float scale = 1; // of the window's width and height, 0.5..1
};

// Sun shadows (docs/shadows.md) and the light shadows of docs/presentation.md "Lights".
struct ShadowSettings {
    ShadowQuality sun = ShadowQuality::High;
    bool light_shadows = true; // hero shadows of searchlights and near lamps (--light-shadows)
    enum class Emergency : std::uint8_t { Off, Sidecar, All };
    Emergency emergency = Emergency::Sidecar; // --emergency-shadows
};

// Original: the game's ground glow cones. New: the low beam and fog lamps (docs/presentation.md).
enum class Headlights : std::uint8_t { Original, New };

// Vehicle and object lights other than headlights. Original: the radiation quads with the mod's
// light maps, as the original game. New: computed lights in their place.
enum class VehicleLights : std::uint8_t { Original, New };

// The better look's extras of docs/presentation.md "Lights" (D-088).
struct LightSettings {
    Headlights headlights = Headlights::New; // vehicle headlights (--headlights)
    VehicleLights vehicle_lights = VehicleLights::Original; // the other lamps (--vehicle-lights)
    bool beacons = true;         // rotating beacons (--beacons)
    float bloom = 1;             // 0 off, 1 as designed
    std::uint8_t bloom_levels = 6; // halved textures of the bloom, 1..6
    bool fog_light = true;       // light scattered in fog and rain (the fog amount is weather)
    std::uint8_t fog_divide = 8; // the fog pass is the frame divided by this
    bool wet_roads = true;       // lamps streak on wet ground (the wetness is weather)
};

struct WaterSettings {
    WaterQuality quality = WaterQuality::High;
};

// Lit house windows at night (stage 2). One schedule for every building (a project decision: the
// engine does not tell homes, offices and shops apart).
struct NightWindowSettings {
    bool on = true;
    float density = 0.75f;      // share of windows that may ever light up, 0..1
    bool ground_light = true;   // their light on the ground through the lamp map
    float brightness = 1.0f;    // of the glow, 0..2 (1 as designed; above 1 bleeds more into the bloom)
};

// Falling rain and snow (stages 3 and 4, the precipitation session): GPU particles in a box
// around the camera. How much falls is weather (sim state); these say how it is drawn.
struct PrecipitationSettings {
    bool on = true;
    float density = 1.0f;     // share of the full particle count, 0..1
    std::uint32_t max_particles = 49152; // flakes per 65536 m^3 at full snow (65536 = 1 a m^3; heavy snow at Ultra)
    bool splashes = true;     // rain splashes on the ground and roofs
    // High and Ultra (D-159): thin streaks of drops of every size lit by all lamps, rings and run-off on
    // what they wet, and the grey veil of the rain over the distance. It draws no splashes.
    bool detailed_rain = true;
    // Far rain and snow: a full-screen pass of world-fixed streaks in this many depth bands (18 m to
    // about 300 m from the eye), so it falls over the whole view, not only around the focus. 0 off.
    std::uint32_t far_layers = 5;
};

// What weather does to surfaces (stages 3 and 4, the ground session): wet roads and puddles from
// the sim's wetness, the fake snow overlay from its snow cover.
struct GroundWeatherSettings {
    bool puddles = true;
    std::uint8_t wet_quality = 2; // 0 off, 1 low (darkening and gloss), 2 high (and lamp streaks, ripples)
    bool snow_cover = true;       // white on up-facing ground and roofs
    bool vehicle_snow = true;     // snow on the roofs of vehicles that stand still
    bool slush = true;            // darker tracks where traffic drives
};

// Thunderstorms (stage 3, the storm session). Lightning is looks and sound only.
struct StormSettings {
    bool flashes = true; // off for players sensitive to flashes; thunder still plays
    float flash_strength = 1.0f; // 0..1
};

// Screen-space reflections (stage 5): a Hi-Z trace on surfaces that ask for it; where it misses,
// the analytic light reflections and the sky. No TAA: only the reflection buffer keeps a history.
struct ReflectionSettings {
    using Quality = SsrQuality; // Off, Low, Medium, High (render/ssr.hpp): resolution and trace steps
    Quality quality = Quality::Medium;
    bool wet_ground = true;            // wet roads and puddles
    bool water = true;
    bool glass = true;                 // building and vehicle windows
    bool car_paint = true;             // glossy vehicle materials
};

// The sky (render/sky.hpp): the size of its map and the samples through its clouds. Off: a plain gradient.
struct SkySettings {
    SkyQuality quality = SkyQuality::Medium;
};

// The target highlight (D-131, render/target_highlight.hpp): while a command that wants a target is
// picked, what it could be used on pulses blue. An interface aid, the same at every tier.
struct TargetHighlightSettings {
    bool on = true;
    float strength = 1.0f; // of the tint, 0..2 (1 as designed)
};

enum class SceneStyle : std::uint8_t { Classic, Photographic };

// Colour presets a player lays over any mod (docs/modding/look.md "Presets"). The names are the files
// of data/engine/OpenEmery/Looks; Off shows the picture as the mod and the scene style have it.
enum class LookPreset : std::uint8_t { Off, Photoreal, Cinematic, Film, Warm, Cold, Vivid };
inline constexpr const char* kLookPresetNames[] = {"off",  "photoreal", "cinematic", "film",
                                                   "warm", "cold",      "vivid"};

struct GraphicsSettings {
    SceneStyle style = SceneStyle::Classic;
    bool mod_shaders = false;
    LookPreset look_preset = LookPreset::Off;
    bool looks = true; // light and colour from look.toml files (docs/modding/look.md)
    GraphicsTier tier = GraphicsTier::High; // the last tier applied; fields may differ (Custom)
    MeshLodThresholds mesh_detail;
    ResolutionSettings resolution;
    AntiAliasingSettings anti_aliasing;
    ShadowSettings shadows;
    LightSettings lights;
    WaterSettings water;
    FireSettings fire; // render/fire.hpp: quality and particle budgets
    NightWindowSettings night_windows;
    PrecipitationSettings precipitation;
    GroundWeatherSettings ground_weather;
    StormSettings storm;
    ReflectionSettings reflections;
    SkySettings sky;
    RaySettings rays;
    bool vehicle_mesh_picking = true; // off uses only the vehicle bounding box
    TargetHighlightSettings target_highlight;
    CombatSettings combat; // render/combat.hpp: blood, bullet holes, muzzle flashes and their counts
    // Later stages add: bounce light (6).

    // Every field as the tier says (docs/graphics-plan.md section 2). Low keeps today's cost on
    // the reference laptop; Ultra may spend about 4 ms more.
    static GraphicsSettings for_tier(GraphicsTier tier);

    // The tier's fields, keeping the choices no tier makes: the scene style, mod shaders and
    // ray tracing. What choosing a preset does.
    GraphicsSettings with_tier(GraphicsTier tier) const;

    // Whether some field differs from `with_tier(tier)`: the settings are "Custom".
    bool is_custom() const;
    // Clamps every number to its range and snaps the MSAA samples to 1, 2, 4 or 8.
    void sanitize();
};

// Every user-facing field once, for saving, "Custom", clamping and the debug HUD's panel
// (visit_graphics_fields below). A stage that adds a field to its sub-struct adds one line there.
struct GraphicsField {
    const char* group; // the sub-struct, and the TOML table
    const char* key;   // the field, and the TOML key: saved files use it, never rename it
    const char* label; // for panels
    const char* help;  // a tooltip; may be empty
};

// The heading of a group of fields in settings menus; a group not named here shows its key.
constexpr const char* graphics_group_title(const char* group) {
    constexpr const char* kTitles[][2] = {{"resolution", "Resolution"},
                                          {"anti_aliasing", "Edges"},
                                          {"appearance", "Appearance"},
                                          {"ray_tracing", "Ray tracing"},
                                          {"shadows", "Shadows"},
                                          {"lights", "Lights"},
                                          {"water", "Water"},
                                          {"fire", "Fire"},
                                          {"sky", "Sky"},
                                          {"picking", "Picking"},
                                          {"night_windows", "Night windows"}};
    for (const auto& t : kTitles) {
        if (std::string_view(t[0]) == group) return t[1];
    }
    return group;
}

// How menus show a choice's value: the names of `visit_graphics_fields` are the keys of saved files.
constexpr const char* graphics_choice_title(const char* name) {
    constexpr const char* kTitles[][2] = {{"off", "Off"},
                                          {"low", "Low"},
                                          {"medium", "Medium"},
                                          {"high", "High"},
                                          {"all", "All"},
                                          {"sidecar", "Sidecar"},
                                          {"classic", "Classic"},
                                          {"photographic", "Photographic"},
                                          {"photoreal", "Photorealistic"},
                                          {"cinematic", "Cinematic"},
                                          {"film", "Film"},
                                          {"warm", "Warm"},
                                          {"cold", "Cold"},
                                          {"vivid", "Vivid"},
                                          {"cpu", "CPU"},
                                          {"gpu", "GPU"}};
    for (const auto& t : kTitles) {
        if (std::string_view(t[0]) == name) return t[1];
    }
    return name;
}

// Calls the visitor once per field; `S` is `GraphicsSettings` or `const GraphicsSettings`. The
// visitor has these templates (T is the field's type, const when `S` is):
//   flag(field, T& bool_value)
//   real(field, T& float_value, float min, float max)
//   whole(field, T& integer_value, unsigned min, unsigned max)
//   one_of(field, T& integer_value, std::span<const std::uint32_t> allowed)
//   choice(field, T& enum_value, std::span<const char* const> names)  // names[i] is value i
template <class S, class V> void visit_graphics_fields(S& s, V&& v) {
    static constexpr const char* kLevels[] = {"off", "low", "high"};
    static constexpr const char* kEmergency[] = {"off", "sidecar", "all"};
    static constexpr std::uint32_t kSamples[] = {1, 2, 4, 8};
    const std::span<const char* const> levels(kLevels), emergency(kEmergency);
    const std::span<const std::uint32_t> samples(kSamples);

    static constexpr const char* kStyles[] = {"classic", "photographic"};
    v.choice({"appearance", "style", "Scene style",
              "Built-in lighting. Mod shaders can replace it when enabled."},
             s.style, std::span<const char* const>(kStyles));
    v.choice({"appearance", "colour_preset", "Colour preset",
              "Colours and light over any mod. Photorealistic calms the loud colours of old mods."},
             s.look_preset, std::span<const char* const>(kLookPresetNames));
    v.flag({"appearance", "mod_shaders", "Allow mod shaders",
            "Run GPU code from mods. Each mod is also trusted on its own."}, s.mod_shaders);
    v.flag({"appearance", "looks", "Light and colour",
            "Apply the look files of the engine (photographic style), mods and maps."}, s.looks);

    static constexpr const char* kRayModes[] = {"off", "cpu", "gpu"};
    v.choice({"ray_tracing", "mode", "Ray tracing",
              "GPU uses Metal or Vulkan ray queries with CPU fallback. CPU uses fewer rays."},
             s.rays.mode, std::span<const char* const>(kRayModes));
    static constexpr const char* kRayQualities[] = {"low", "medium", "high"};
    v.choice({"ray_tracing", "quality", "Ray quality", "Resolution and rays of the traced lighting."},
             s.rays.quality, std::span<const char* const>(kRayQualities));
    v.flag({"ray_tracing", "shadows", "Dynamic sun shadows", "Trace shadows of scenery, vehicles and people."},
           s.rays.shadows);
    v.flag({"ray_tracing", "reflections", "Scene reflections", "Wet roads, vehicle paint, glass and water."},
           s.rays.reflections);
    v.flag({"ray_tracing", "emergency", "Emergency lighting", "Trace lamp shadows and reflected light."},
           s.rays.emergency);
    v.flag({"ray_tracing", "indirect", "Global illumination", "One diffuse bounce on visible surfaces."},
           s.rays.indirect);
    v.flag({"ray_tracing", "sky_occlusion", "Ground ambient occlusion",
            "Darken ground that sees little of the sky (maps)."},
           s.rays.sky_occlusion);

    v.real({"mesh_detail", "coarse_px", "Coarse mesh limit", "Maximum screen diameter in pixels."},
           s.mesh_detail.coarse_px, 0.f, 256.f);
    v.real(
        {"mesh_detail", "medium_px", "Medium mesh limit", "Use full detail above eight times this diameter."},
        s.mesh_detail.medium_px, 0.f, 512.f);
    v.real({"mesh_detail", "cull_px", "Smallest object",
            "Skip objects smaller than this many pixels (never people)."},
           s.mesh_detail.cull_px, 0.f, 32.f);
    v.real({"mesh_detail", "card_px", "Picture cards",
            "Objects up to this many pixels are drawn as flat pictures of themselves. 0: never."},
           s.mesh_detail.card_px, 0.f, 64.f);
    v.real({"resolution", "scale", "Render scale",
            "Draws the scene smaller and enlarges it; the interface stays sharp. Lower is much faster."},
           s.resolution.scale, 0.5f, 1.0f);
    v.one_of({"anti_aliasing", "msaa_samples", "MSAA samples",
              "Multisampling of the scene. 1 disables MSAA. The GPU may use fewer samples."},
             s.anti_aliasing.msaa_samples, samples);
    v.choice({"anti_aliasing", "smaa", "SMAA", "Edge smoothing of the finished image (stage 1)."},
             s.anti_aliasing.smaa, levels);

    v.choice({"shadows", "sun", "Sun shadows", "--shadows"}, s.shadows.sun, levels);
    v.flag({"shadows", "light_shadows", "Light shadows",
            "Real shadows of searchlights and near lamps (--light-shadows)."},
           s.shadows.light_shadows);
    v.choice({"shadows", "emergency", "Emergency shadows",
              "Which emergency lamps cast shadows (--emergency-shadows): none, vehicles with a light "
              "sidecar, or all."},
             s.shadows.emergency, emergency);

    static constexpr const char* kHeadlights[] = {"original", "new"};
    v.choice({"lights", "headlights", "Headlights",
              "Original: the ground glow of the original game. New: a low beam that turns into fog "
              "lamps in bad weather (--headlights)."},
             s.lights.headlights, std::span<const char* const>(kHeadlights));
    static constexpr const char* kVehicleLights[] = {"original", "new"};
    v.choice({"lights", "vehicle_lights", "Signal lights",
              "Blue, blinker, brake and special lights. Original: the mod's light maps. New: "
              "computed light on the surroundings (--vehicle-lights)."},
             s.lights.vehicle_lights, std::span<const char* const>(kVehicleLights));
    v.flag({"lights", "beacons", "Beacons turn", "Rotating beacons of light sidecars (--beacons)."},
           s.lights.beacons);
    v.real({"lights", "bloom", "Bloom", "Glow around lamps, coronas and fire; 0 is off (--bloom)."},
           s.lights.bloom, 0.0f, 4.0f);
    v.whole({"lights", "bloom_levels", "Bloom levels",
             "Quality: halved textures of the bloom; fewer give a tighter glow for less."},
            s.lights.bloom_levels, 1u, 6u);
    v.flag({"lights", "fog_light", "Fog light",
            "Light scattered in fog and rain. The amount of fog is weather (--fog)."},
           s.lights.fog_light);
    v.whole({"lights", "fog_divide", "Fog resolution divisor",
             "Quality: the fog's pass is the frame divided by this; higher is cheaper."},
            s.lights.fog_divide, 2u, 16u);
    v.flag({"lights", "wet_roads", "Wet roads",
            "Lamps streak on wet ground. The wetness is weather (--wet)."},
           s.lights.wet_roads);

    static constexpr const char* kSkies[] = {"off", "low", "medium", "high"};
    v.choice({"sky", "quality", "Sky",
              "Sun, moon, stars and clouds, behind the scene and in reflections (--sky)."},
             s.sky.quality, std::span<const char* const>(kSkies));
    v.choice({"water", "quality", "Water", "--water"}, s.water.quality, levels);

    v.choice({"fire", "quality", "Fire effects", "Fire, smoke and explosions (--fire)."}, s.fire.quality,
             levels);
    v.whole({"fire", "budget_high", "Particles (high)", "Particles per frame at High fire quality."},
            s.fire.budget_high, 1024u, 262144u);
    v.whole({"fire", "budget_low", "Particles (low)", "Particles per frame at Low fire quality."},
            s.fire.budget_low, 512u, 131072u);
    v.whole({"fire", "lights_high", "Fire lights (high)", "Lights from fires at High fire quality."},
            s.fire.lights_high, 0u, 16u);
    v.whole({"fire", "lights_low", "Fire lights (low)", "Lights from fires at Low fire quality."},
            s.fire.lights_low, 0u, 16u);

    v.flag({"night_windows", "on", "Lit windows", "Lit house windows at night (stage 2)."},
           s.night_windows.on);
    v.real({"night_windows", "density", "Window density",
            "Share of windows that may ever light up."},
           s.night_windows.density, 0.0f, 1.0f);
    v.flag({"night_windows", "ground_light", "Window light on the ground",
            "Their light on the ground in front of them, through the lamp map."},
           s.night_windows.ground_light);
    v.real({"night_windows", "brightness", "Window brightness",
            "Glow of the lit windows; 1 as designed, above 1 bleeds more into the bloom."},
           s.night_windows.brightness, 0.0f, 2.0f);

    v.flag({"precipitation", "on", "Rain and snow", "Falling rain and snow (the weather still acts)."},
           s.precipitation.on);
    v.real({"precipitation", "density", "Drop density", "Share of the full particle count."},
           s.precipitation.density, 0.0f, 1.0f);
    v.whole({"precipitation", "max_particles", "Max drops", "Flakes per 65536 cubic metres at full snow (65536: one a cubic metre)."},
            s.precipitation.max_particles, 1024u, 262144u);
    v.flag({"precipitation", "splashes", "Splashes",
            "Rain splashes on the ground and roofs (not with detailed rain)."},
           s.precipitation.splashes);
    v.flag({"precipitation", "detailed_rain", "Detailed rain",
            "Fine streaks lit by every lamp, rings on wet ground, drifting veils of rain."},
           s.precipitation.detailed_rain);
    v.whole({"precipitation", "far_layers", "Far layers",
             "Depth bands of distant rain and snow over the whole view (one cheap full-screen pass); 0 off."},
            s.precipitation.far_layers, 0u, 8u);

    v.flag({"ground_weather", "puddles", "Puddles", "Puddles fill low spots as the ground gets wet."},
           s.ground_weather.puddles);
    v.whole({"ground_weather", "wet_quality", "Wet ground",
             "0 off, 1 darker and glossy, 2 also lamp streaks and rain ripples."},
            s.ground_weather.wet_quality, 0u, 2u);
    v.flag({"ground_weather", "snow_cover", "Snow cover", "Snow on up-facing ground and roofs."},
           s.ground_weather.snow_cover);
    v.flag({"ground_weather", "vehicle_snow", "Snow on vehicles",
            "Snow on the roofs of vehicles that stand still."},
           s.ground_weather.vehicle_snow);
    v.flag({"ground_weather", "slush", "Slush tracks", "Darker tracks where traffic drives in snow."},
           s.ground_weather.slush);

    v.flag({"storm", "flashes", "Lightning flashes",
            "Off for players sensitive to flashes; thunder still plays."},
           s.storm.flashes);
    v.real({"storm", "flash_strength", "Flash strength", ""}, s.storm.flash_strength, 0.0f, 1.0f);

    static constexpr const char* kReflectionLevels[] = {"off", "low", "medium", "high"};
    v.choice({"reflections", "quality", "Reflections",
              "Screen-space reflections: resolution and trace steps (stage 5)."},
             s.reflections.quality, std::span<const char* const>(kReflectionLevels));
    v.flag({"reflections", "wet_ground", "On wet ground", "Wet roads and puddles reflect."},
           s.reflections.wet_ground);
    v.flag({"reflections", "water", "On water", ""}, s.reflections.water);
    v.flag({"reflections", "glass", "On glass", "Building and vehicle windows."}, s.reflections.glass);
    v.flag({"reflections", "car_paint", "On car paint", "Glossy vehicle materials."},
           s.reflections.car_paint);

    v.flag({"picking", "vehicle_mesh", "Vehicle mesh picking",
            "On checks vehicle triangles for precise clicks. Off uses faster bounding boxes that can "
            "include empty space beside a vehicle."},
           s.vehicle_mesh_picking);

    v.flag({"target_highlight", "on", "Target highlight",
            "While a command waits for a target, what it could be used on pulses blue."},
           s.target_highlight.on);
    v.real({"target_highlight", "strength", "Highlight strength", "Of the blue tint; 1 as designed."},
           s.target_highlight.strength, 0.0f, 2.0f);

    v.flag({"combat", "blood", "Blood", "Blood pools, trails and spurts of hit persons."}, s.combat.blood);
    v.flag({"combat", "decals", "Bullet holes", "Holes and cracked glass where shots hit."}, s.combat.decals);
    v.flag({"combat", "muzzle_lights", "Muzzle light", "A short light at every shot."},
           s.combat.muzzle_lights);
    v.flag({"combat", "tracers", "Tracers", "A faint streak along a rifle's shot."}, s.combat.tracers);
    v.whole({"combat", "max_pools", "Blood pools", "Pools kept; the oldest fade out."}, s.combat.max_pools, 0u,
            256u);
    v.whole({"combat", "max_drops", "Blood drops", "Drops of blood trails kept; the oldest fade out."},
            s.combat.max_drops, 0u, 2048u);
    v.whole({"combat", "max_holes", "Holes kept", "Bullet holes and cracked glass kept; the oldest fade out."},
            s.combat.max_holes, 0u, 1024u);
    v.whole({"combat", "budget", "Particles", "Particles per frame for flashes, spurts, sparks and dust."},
            s.combat.budget, 512u, 65536u);
}

// The settings file (docs/presentation.md "Graphics settings"): TOML, schema 1, kind "graphics",
// every field written. The canonical text: the same settings always give the same bytes.
std::string write_graphics_settings(const GraphicsSettings& settings);

struct GraphicsSettingsFile {
    GraphicsSettings settings;
    std::vector<std::string> warnings; // what was left out or clamped, and why
};

// Starts from the file's tier (High without one); keys the file lacks keep the tier's value,
// unknown keys are ignored, a wrong type is left out and a number out of range is clamped, each
// with a warning. Fails only on bad TOML, another kind of file or a newer schema. Never crashes.
Result<GraphicsSettingsFile> read_graphics_settings(std::string_view text);

// Reads `file`. A missing file gives the defaults (`found` false); an unreadable or bad one gives
// the defaults and a warning. The path lookup is the program's (the preferences folder).
struct GraphicsSettingsLoad {
    GraphicsSettings settings;
    bool found = false;
    std::vector<std::string> warnings;
};
GraphicsSettingsLoad load_graphics_settings(const std::filesystem::path& file);

// Writes `file` (and its folder) through a temporary file, so that a crash never leaves half a file.
Result<void> save_graphics_settings(const std::filesystem::path& file, const GraphicsSettings& settings);

} // namespace oe::render
