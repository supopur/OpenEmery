#pragma once
// What a vehicle's light sidecar (<name>.oelights.toml, codec/native/lights.hpp) says on top of
// the prototype's legacy lights: emergency lights with range and shape, rotating beacons, step
// patterns and the groups that switch them. Design: docs/presentation.md "Lights", "Step 8 spec".
// Format-free; positions are in prototype units, ranges in units (the file writes metres).

#include "oe/core/math.hpp"
#include "oe/model/light.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace oe::model {

inline constexpr float kUnitsPerMetre = 65; // prototype and world units

// Limits of one sidecar; what does not fit is left out with a warning.
inline constexpr std::size_t kMaxSetupLights = 256;
inline constexpr std::size_t kMaxSetupBeacons = 8;
inline constexpr std::size_t kMaxGlowSurfaces = 64;
inline constexpr std::size_t kMaxSetupPolygons = 16; // of one light
inline constexpr std::size_t kMaxPolygonPoints = 16;
inline constexpr std::size_t kMaxLightMoves = 256;
inline constexpr std::size_t kMaxHiddenLamps = 256;
inline constexpr std::size_t kMaxSetupPatterns = 32;
inline constexpr std::size_t kMaxSetupGroups = 32; // a bit each
inline constexpr std::size_t kMaxPatternRows = 64;
inline constexpr std::uint32_t kMaxPatternSteps = 64;
inline constexpr std::size_t kMaxLightName = 64; // bytes of a group, pattern, light or beacon name
inline constexpr int kMaxBeams = 4;

// How the light spreads. Each is a small fixed lookup in the shader (render/light_shapes.hpp).
enum class LightShape : std::uint8_t {
    Omni,   // all round
    Round,  // a spot with a cone angle and a soft edge
    Wide,   // a wide flood lens: broad and even
    Linear, // a light bar head: wide sideways, narrow up and down
};

// How the lamp switches: at once, or with the rise and fall of a filament.
enum class LightSource : std::uint8_t { Led, Halogen };

// The lamp a wig-wag row drives. It pauses while that side's blinker is on and, for a tail
// lamp, while the vehicle brakes: the lamp then follows its normal switch.
enum class WigWag : std::uint8_t { None, HeadLeft, HeadRight, TailLeft, TailRight };

// An emergency light: either a new one (with a position) or the settings of legacy lights of the
// prototype, which keep their coronas, lit polygons and radiation quads.
struct SetupLight {
    std::string id;
    std::vector<std::uint32_t> legacy; // legacy light ids it takes over
    std::optional<Vec3> position;      // a new light's; for legacy ones it moves the surface light
    std::optional<Color8> color;       // of the light it casts, and of a generated corona
    std::optional<float> range;        // units
    std::optional<float> intensity;    // 1: as bright as a blue lamp
    std::optional<LightShape> shape;   // default: the legacy light's, else omni
    std::optional<Vec3> direction;     // object space; default: out of the body
    std::optional<float> cone;         // half angle of a round shape, degrees
    LightSource source = LightSource::Led;
    float rise = 0.08f, fall = 0.14f; // seconds, of a halogen lamp
    std::optional<Flash> flash;       // while a group without a pattern row lights it
    std::optional<Corona> corona;     // replaces the legacy corona; a new light without one gets a glow
    // Lit polygons and the radiation quad, in the vehicle's space. They take the place of those
    // of all the lamps it takes over and switch with the first of them.
    std::vector<LitPolygon> polygons;
    std::optional<GroundGlow> glow;
    // Runtime-only: folded root child name when merged from an attached prototype, empty for root.
    std::string attachment;
    bool default_enabled = true;
};

// A legacy lamp put somewhere else: its corona and the light it casts. Lamps of one id share a
// switch and there can be several; `index` picks one in prototype order, else all of them move.
struct LightMove {
    std::uint32_t legacy = 0;
    std::optional<std::uint32_t> index;
    Vec3 position; // the vehicle's space
};

// A rotating light. Angles in degrees from the vehicle's front, positive to the left.
struct Beacon {
    std::string id;
    Vec3 position;
    Color8 color{40, 90, 255, 255};
    float rpm = 120; // turns a minute; negative: clockwise
    int beams = 1;   // evenly spaced, 1 .. kMaxBeams
    float cone = 16; // half angle of each beam, degrees
    float range = 25 * kUnitsPerMetre;
    float intensity = 1;
    LightShape shape = LightShape::Round;
    std::vector<std::string> groups;           // switched by these
    std::optional<Corona> corona;              // default: a generated glow
    std::optional<std::array<float, 2>> sweep; // SLR mode: back and forth between two angles
    std::optional<float> angle;                // held at one angle
    float start = 0;                           // angle at time 0
    std::vector<std::uint32_t> replaces;       // legacy light ids hidden while it shows
    // Runtime-only: folded root child name when merged from an attached prototype, empty for root.
    std::string attachment;
    bool default_enabled = true;
};

// One row of a step pattern: the lights it drives and in which steps they are on.
struct PatternRow {
    std::vector<std::string> lights; // SetupLight ids
    WigWag wigwag = WigWag::None;
    std::uint64_t on = 0; // bit i: on in step i
};

struct StepPattern {
    std::string id;
    float bpm = 600; // steps a minute
    std::uint32_t steps = 1;
    std::vector<PatternRow> rows;
};

// A group scripts switch. A light in more than one active group follows the highest priority
// (equal: the one whose name sorts later).
struct LightGroupDef {
    std::string name;
    int priority = 0;
    std::vector<std::string> lights;   // SetupLight ids, flashing by their own `flash` (or steady)
    std::vector<std::string> patterns; // StepPattern ids
};

// A script can address one installation of a group. Keep these out of the authored
// groups so a second copy cannot consume a bit needed by a vehicle-wide switch.
struct MountedLightGroup {
    std::string path, group;
    std::size_t first_light = 0, end_light = 0;
    std::size_t first_beacon = 0, end_beacon = 0;
};

// Add one attachment in file order. Both loaders use the same duplicate suffixes and limits.
void add_mounted_groups(std::vector<MountedLightGroup>& paths, const std::string& prefix,
                        std::vector<std::string> names, const MountedLightGroup& range = {});

// Model geometry that glows with a light (presentation.md "Emissive surfaces from glTF
// models"). Mesh names identify prototype children. External models and materials are reserved.
struct GlowSurface {
    std::string light;    // the SetupLight or Beacon it follows
    std::string mesh;     // the mesh of the vehicle's (or `model`'s) glTF that glows,
    std::string material; // or every mesh of this material
    std::string model;    // a light-head glTF of its own, beside the prototype; "" the vehicle's
    Vec3 position;        // where that light head sits on the vehicle
    float intensity = 1;
};

struct LightSetup {
    bool sync = false; // the patterns run from the world clock: all synced vehicles flash together
    // The groups the legacy blue light switch (EnableBlueLights) turns on.
    std::vector<std::string> blue_switch;
    std::vector<SetupLight> lights;
    std::vector<Beacon> beacons;
    std::vector<StepPattern> patterns;
    std::vector<LightGroupDef> groups;
    std::vector<MountedLightGroup> mounted_groups; // runtime only
    std::vector<GlowSurface> surfaces;
    std::vector<LightMove> moves;
    // Legacy light ids whose lamps draw nothing: no corona, polygon, quad or cast light. A sidecar
    // light that takes such an id over still shows.
    std::vector<std::uint32_t> hidden;

    bool empty() const {
        return lights.empty() && beacons.empty() && groups.empty() && moves.empty() && hidden.empty();
    }
};

// Merges a child prototype's light setup into a parent's, transforming geometry into parent space
// and scoping light/beacon/pattern IDs with `scope` so multiple instances of the same child
// prototype (e.g., two identical lightbars) never collide. Group names stay shared.
void merge_child_light_setup(LightSetup& dst, const LightSetup& src, const Mat4& transform,
                             const std::string& scope, const std::string& attachment,
                             bool default_enabled = true, const std::string& group_prefix = {});

// What scripts set on a vehicle's beacons while the game runs (replicated; the renderer computes
// the angle from it, render::beacon_angle).
struct BeaconControl {
    std::string beacon; // "" all of the vehicle's
    bool has_angle = false;
    float angle = 0; // held here, degrees
    bool has_sweep = false;
    float sweep_min = 0, sweep_max = 0;
    bool has_rpm = false;
    float rpm = 0;
    bool frozen = false;  // held where it was at `frozen_at`
    double frozen_at = 0; // seconds of game time
    bool operator==(const BeaconControl&) const = default;
};

} // namespace oe::model
