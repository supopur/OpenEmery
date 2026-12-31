#pragma once
// A material made in the editor (docs/formats/native-material.md): pictures and values of a surface, named
// as in Blender's Principled BSDF. Looks only: the simulation never reads one.

#include "oe/core/math.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace oe::model {

// A picture of a material: the file, and which channel of it holds the value. '\0': the whole picture
// (colours, normals), or its brightness channel (red) for a single value.
struct MapRef {
    std::string path;
    char channel = 0; // 'r', 'g', 'b', 'a' or 0
    bool empty() const { return path.empty(); }
    bool operator==(const MapRef&) const = default;
};

enum class MaterialType : std::uint8_t { Standard, CarPaint, Glass, Foliage, Layered };
enum class MaterialAlpha : std::uint8_t { Opaque, Cutout, Blend };
// How visible repeats are hidden. Natural mixes random pieces of the picture (grass, gravel);
// Patterned keeps it whole and varies its brightness softly (bricks, cobbles).
enum class BreakUp : std::uint8_t { Off, Natural, Patterned };

struct MaterialLayer {
    std::string material; // another material's file
    MapRef mask;          // where it lies; empty: everywhere, by `amount` and height alone
    float amount = 1;     // 0..1
    float height_blend = 0.5f; // 0: a soft mix; 1: only where the layer below is low
    bool operator==(const MaterialLayer&) const = default;
};

struct SurfaceMaterial {
    MaterialType type = MaterialType::Standard;

    MapRef base_color, normal, roughness, metallic, height, occlusion, alpha, emission;

    // Values. With a map they multiply it (the range: remaps it).
    Vec4 color{1, 1, 1, 1}; // sRGB as picked, and opacity
    float roughness_value = 0.5f;            // without a map
    float roughness_min = 0, roughness_max = 1; // with one
    bool gloss = false;                      // the roughness map is a gloss map: inverted
    float metallic_value = 0;                // the reader makes it 1 for a map without a value
    float occlusion_strength = 1;
    float normal_strength = 1;
    bool normal_directx = false; // green points down
    float height_cm = 5;         // from the lowest to the highest point
    float height_level = 0.5f;   // the map's value that lies at the mesh's surface
    float ior = 1.5f;
    Vec3 emission_color{1, 1, 1}; // sRGB
    float emission_strength = 0;
    float coat = 0, coat_roughness = 0.1f;
    float flakes = 0;       // metal flakes under the coat (car paint)
    float translucency = 0; // light shining through (leaves)
    float absorbs = 0.5f;   // how much rain darkens it: 0 tiles and metal, 1 soil and brick
    MaterialAlpha alpha_mode = MaterialAlpha::Opaque;
    float alpha_cutoff = 0.5f;

    float size_m[2] = {2, 2}; // one repeat, in metres, where it is laid by the world
    float rotation = 0;       // degrees
    Vec2 uv_scale{1, 1}, uv_offset{}; // on a model's own UVs
    BreakUp break_up = BreakUp::Off;
    bool seamless = false;    // blend the pictures' edges into each other when they do not match
    float edge_blend = 0;     // 0..1: how much a ground polygon's soft border follows the height map
    std::uint32_t resolution = 0; // longest side of what is made of the pictures; 0: what it can show

    std::vector<MaterialLayer> layers; // Layered: on top of the maps above, in order

    bool operator==(const SurfaceMaterial&) const = default;
};

} // namespace oe::model
