#pragma once
// The user's graphics settings (docs/graphics-plan.md section 2, D-120): one plain struct with one
// sub-struct per effect. A quality tier sets every field; the user may then change any single one
// ("Custom"). Graphics are client-only: these settings are saved per user, never in maps or mods,
// and never replicated (D-093). The viewer, the game client and the editor's viewport read it.
//
// Ownership while the graphics plan runs: stage 0a fills in the existing switches, the tiers,
// saving and the debug HUD panel; every later stage owns its own sub-struct and adds its fields
// and tier values there. Add fields, do not rename them: saved files use the field names.

#include "oe/render/fire.hpp"
#include "oe/render/shadows.hpp"
#include "oe/render/water.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace oe::render {

enum class GraphicsTier : std::uint8_t { Low, Medium, High, Ultra };

const char* to_string(GraphicsTier tier);
std::optional<GraphicsTier> parse_graphics_tier(std::string_view text); // "low", "medium", ...

// Edges: MSAA in the scene pass, SMAA 1x on the tone-mapped image (stage 1). No TAA (D-120).
// Low uses SMAA alone (msaa_samples = 1); Medium and up use MSAA plus SMAA.
struct AntiAliasingSettings {
    std::uint32_t msaa_samples = 4; // 1, 2, 4 or 8; needs a restart (pipelines are built for it)
    enum class Smaa : std::uint8_t { Off, Low, High };
    Smaa smaa = Smaa::High; // Low and High differ in thresholds and search steps (stage 1)
};

// Sun shadows (docs/shadows.md) and the light shadows of docs/presentation.md "Lights".
struct ShadowSettings {
    ShadowQuality sun = ShadowQuality::High;
    bool light_shadows = true; // hero shadows of searchlights and near lamps (--light-shadows)
    enum class Emergency : std::uint8_t { Off, Sidecar, All };
    Emergency emergency = Emergency::Sidecar; // --emergency-shadows
};

// The better look's extras of docs/presentation.md "Lights" (D-088).
struct LightSettings {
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

// Lit house windows at night (stage 2). One schedule for every building (the maintainer: the
// engine does not tell homes, offices and shops apart).
struct NightWindowSettings {
    bool on = true;
    float density = 0.7f;       // share of windows that may ever light up, 0..1
    bool ground_light = true;   // their light on the ground through the lamp map
    float brightness = 1.0f;    // of the glow, 0..2 (1 as designed; above 1 bleeds more into the bloom)
};

struct GraphicsSettings {
    GraphicsTier tier = GraphicsTier::High; // the last tier applied; fields may differ (Custom)
    AntiAliasingSettings anti_aliasing;
    ShadowSettings shadows;
    LightSettings lights;
    WaterSettings water;
    FireSettings fire; // render/fire.hpp: quality and particle budgets
    NightWindowSettings night_windows;
    // Later stages add: rain (3), snow (4), reflections (5), bounce light (6).

    // Every field as the tier says (docs/graphics-plan.md section 2). Low keeps today's cost on
    // the MacBook Air; Ultra may spend about 4 ms more.
    static GraphicsSettings for_tier(GraphicsTier tier);
};

} // namespace oe::render
