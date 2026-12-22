#pragma once
// Fire data: how materials burn, and where objects and maps can burn.
//
// Format-free: the legacy codec fills these from Specs/materials.xml, from the
// FireChild nodes of prototypes and from the FireObjects of maps. How each original
// field maps here is in docs/fire.md, "Materials".

#include "oe/core/math.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::model {

// Per-instance overrides refer to indices in the map and its object's fire prototype.
struct InitialFire {
    std::size_t placement = 0;
    std::size_t child = 0;
    bool active = true;
    bool burning = true;
};

// Classes of fire by what burns, as the European fire classes (A, B, C, D, F) plus
// electrical fires. The class decides which extinguishing agents work.
enum class FireClass : std::uint8_t {
    Solid,      // A: wood, paper, textiles, plastics, buildings
    Liquid,     // B: petrol, oil, solvents
    Gas,        // C: propane, natural gas
    Metal,      // D: magnesium, sodium
    Electrical, // live electrical equipment (old class E)
    CookingOil, // F: fat and cooking oil
    Count
};
inline constexpr std::size_t kFireClassCount = static_cast<std::size_t>(FireClass::Count);

// Parses an explicit fire class name or letter ("solid"/"A", "liquid"/"B",
// "gas"/"C", "metal"/"D", "electrical"/"E", "cooking_oil"/"grease"/"F"),
// case-insensitive. Returns nullopt when unrecognised.
std::optional<FireClass> parse_fire_class(std::string_view name);

// Real-world fire behaviour categories mapped from legacy material names and Inhouse
// flags (docs/fire-research.md, "Mapping the original's material values").
enum class FireCategory : std::uint8_t {
    Standard,
    Room,
    Building,
    Car,
    Lorry,
    Tree,
    Bush,
    Grass,
    Petrol,
    Oil,
    Gas,
    Electrical,
    Fryer,
    Metal,
    Tyres,
    Plastic,
    Explosion,
    Person,
    Count
};
inline constexpr std::size_t kFireCategoryCount = static_cast<std::size_t>(FireCategory::Count);

// How a material burns. Field names say what the engine does with each value; the
// original's attribute names are in the comments.
struct FireMaterial {
    std::string name;
    float ignition_heat = 0;   // combustion: heat it absorbs before it ignites
    float heat_output = 0;     // maxtemp: heat per second a full fire gives off
    float burn_time = 0;       // burntime: seconds of full fire until burnt out
    float growth_time = 0;     // chargetime: seconds from ignition to full fire
    float cooling = 0;         // cooling: heat lost per second while not heated
    float heat_resistance = 0; // heatres: heat per second taken without effect
    float force = 0;           // force: strength of its explosion
    float force_radius = 0;    // forceradius: radius of its explosion
    bool explodes = false;     // explode: it explodes when it burns out or is destroyed
    // Optional OpenEmery extension ("fireclass" XML attribute). When unset, legacy
    // material names only infer FireCategory for visuals/smoke, never agent rules.
    std::optional<FireClass> fire_class;

    bool operator==(const FireMaterial&) const = default;
};

struct FireMaterials {
    std::vector<FireMaterial> materials;

    // The material with this name (ASCII case ignored), or nullptr. The last one wins
    // when a name is listed twice.
    const FireMaterial* find(std::string_view name) const;
    bool operator==(const FireMaterials&) const = default;
};

struct FireEffect {
    std::string name;
    Vec3 position; // prototype space, or an offset from the map fire centre
    Vec3 rotation; // heading, pitch, roll in degrees
    bool operator==(const FireEffect&) const = default;
};

struct FireStages {
    std::vector<FireEffect> small, large;
    bool operator==(const FireStages&) const = default;
};

// A place on an object that can burn (a prototype's FireChild).
struct FireChildSpec {
    std::string name;     // "FireObject" in most prototypes
    std::uint32_t id = 0; // unique within the prototype
    Vec3 position;        // in the object's model space
    float inner_radius = 0; // the flames' extent (likely)
    float outer_radius = 0; // reach of the fire's heat (likely)
    std::string material;   // FireMaterial name; empty: the object's own material
    bool inside = false;    // Inhouse: a fire inside a building
    bool unlink = false;    // Unlink: meaning unknown
    std::optional<FireClass> fire_class; // optional OpenEmery FireClass extension

    FireStages effects{};
    bool operator==(const FireChildSpec&) const = default;
};

// What of a prototype concerns fire.
struct FirePrototype {
    std::string material;                // the object's own material ("Car", "Person"); may be empty
    std::optional<FireClass> fire_class; // optional OpenEmery FireClass extension on prototype
    std::vector<FireChildSpec> children; // its fire children, in file order
    float smoke_level_duration = 0;      // SmokeLevelDuration (vehicles); meaning unknown
    bool has_half_burned_model = false;
    bool has_full_burned_model = false;

    bool operator==(const FirePrototype&) const = default;
};

// A FireObject placed on a map on its own (oil pools, burning debris).
struct MapFireObject {
    std::uint32_t id = 0;
    std::string name;
    Vec3 position;
    float inner_radius = 0;
    float outer_radius = 0;
    std::string material;
    std::optional<FireClass> fire_class;

    FireStages effects{};
    bool operator==(const MapFireObject&) const = default;
};

std::string_view fire_class_name(FireClass c);
std::string_view fire_category_name(FireCategory c);
FireCategory classify_material_category(std::string_view material_name, bool inside = false);
FireClass category_fire_class(FireCategory c);

} // namespace oe::model
