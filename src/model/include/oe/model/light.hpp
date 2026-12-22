#pragma once
// Light emitters of a prototype: vehicle lamps, street lamps, windows, traffic lights. Format-free:
// the legacy codec fills it from the prototype's <lights> (docs/formats/e4p.md) and converts the
// legacy units here (docs/legacy/vehicle-lights.md). Design: docs/presentation.md "Lights".

#include "oe/core/math.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace oe::model {

// What switches a light on (docs/legacy/vehicle-lights.md "Which switch turns a light on").
enum class LightGroup : std::uint8_t {
    Standard, // by its schedule
    Brake,
    Blue,
    Head,
    Special,
    TrafficGreen,
    TrafficYellow,
    TrafficRed,
    BlinkerLeft,
    BlinkerRight,
};
inline constexpr std::uint32_t kLightGroupCount = 10;

// When a standard light is on by itself.
enum class LightSchedule : std::uint8_t { Always, Night, RandomNight };

// level(t) = s <= threshold ? 0 : (full ? 1 : s), with s = sin(2 pi (rate_hz t + phase)) and t the
// seconds since the light was switched on. rate_hz 0: steady.
struct Flash {
    float rate_hz = 0;
    float phase = 0;     // cycles, [0, 1)
    float threshold = 0; // 0 .. 1
    bool full = true;    // full brightness above the threshold, else the sine itself
    bool operator==(const Flash&) const = default;
};

struct Color8 {
    std::uint8_t r = 255, g = 255, b = 255, a = 255;
    bool operator==(const Color8&) const = default;
};

// A glow sprite facing the camera at the light's position. The light's colour does not tint it.
struct Corona {
    std::string texture; // file name in Textures/Coronas/
    float size = 0;      // prototype units, in the world (the sprite's side)
    bool operator==(const Corona&) const = default;
};

// How a lit polygon changes what is under it (display space: s the polygon, d the screen).
enum class PolygonBlend : std::uint8_t {
    Brighten, // d (1 + s), flat colour
    Glow,     // d (1 + s), times the glow texture
    Darken,   // d s
};

struct LitPolygon {
    std::vector<Vec3> points; // prototype space, ordered around the closed outline
    Color8 color;
    std::string texture; // file name in Textures/Lightmaps/ when the polygon is textured, else ""
    PolygonBlend blend = PolygonBlend::Brighten;
    bool operator==(const LitPolygon&) const = default;
};

// The textured quad that brightens what is seen under it ("radiation"): d (1 + s).
struct GroundGlow {
    std::array<Vec3, 4> corners; // flat; texture corners: top left, top right, bottom right, bottom left
    std::string texture;         // file name in Textures/Lightmaps/
    Color8 color;
    bool operator==(const GroundGlow&) const = default;
};

struct Light {
    std::uint32_t id = 0; // unique within a prototype
    LightGroup group = LightGroup::Standard;
    LightSchedule schedule = LightSchedule::Always;
    std::uint8_t states = 7; // damage states the light works in (legacy burnstatus; unconfirmed)
    Vec3 position;           // of the corona
    Flash flash;
    std::optional<Corona> corona;
    std::vector<LitPolygon> polygons;
    std::optional<GroundGlow> glow;
    bool operator==(const Light&) const = default;
};

} // namespace oe::model
