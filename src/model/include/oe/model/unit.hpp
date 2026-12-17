#pragma once
// Unit data of a prototype: what the simulation needs to move units, seat people in
// vehicles and find the points where people work at an object (doors, entrances).
//
// Format-free: the legacy codec fills it from the prototype (.e4p) and from the
// vehicle catalogue (Specs/vehicles.xml). Field mapping: docs/sim.md, "Unit prototypes".

#include "oe/core/math.hpp"
#include "oe/model/person.hpp"
#include "oe/model/terrain_types.hpp"

#include <cstdint>
#include <string>
#include <optional>
#include <vector>

namespace oe::model {

// What a door is used for.
enum class DoorUse : std::uint8_t {
    None = 0,
    Equipment = 1, // where equipment is taken out
    Person = 2,    // where the crew gets in and out
    Special = 3,   // rear doors (stretchers, prisoners, dogs)
};

// Equipment a person holds (one item at a time) or a unit carries for others to take.
// Bit values as the legacy EquipmentType, so scripts pass them through unchanged.
enum Equipment : std::uint32_t {
    kEquipNone = 0,
    kEquipFireExtinguisher = 1u << 0,
    kEquipShears = 1u << 1,
    kEquipChainsaw = 1u << 2,
    kEquipJumppad = 1u << 3,
    kEquipRoadblock = 1u << 4,
    kEquipFlashGrenade = 1u << 5,
    kEquipPistol = 1u << 6,
    kEquipRifle = 1u << 7,
    kEquipFireHose = 1u << 8,
    kEquipFireAxe = 1u << 9,
    kEquipEmergencyCase = 1u << 10,
    kEquipStarterFlag = 1u << 11,
    kEquipRedirectSign = 1u << 12,
    kEquipThwCase = 1u << 13,
    kEquipMegaphone = 1u << 14,
    kEquipJackhammer = 1u << 15,
    kEquipBottle = 1u << 16,
    kEquipLaptop = 1u << 17,
    kEquipDealerCase = 1u << 18,
    kEquipTvCamera = 1u << 19,
};

struct UnitDoor {
    Vec3 position; // in prototype space (x forward, y left, z up)
    DoorUse use = DoorUse::None;
    bool entrance = false; // the entrance of a building
};

// An attached child prototype of a unit (Children, Wheels, Doors, Superstructures): what
// GameObject::HasChild, SetChildEnabled and GetChildPosition address.
struct UnitChild {
    std::string name;
    std::int32_t id = 0;    // the child's ID (its index in the list when the prototype gives none)
    Vec3 position;          // in prototype space
    bool instantiate = true; // made with the object (**likely**: enabled from the start)
    bool operator==(const UnitChild&) const = default;
};

// Per-unit shooting stats (OpenEmery extension, docs/sim.md "Violence"): what mods can define for a
// person or a vehicle with a rifle. A value of 0 (accuracy: negative) means the simulation's
// CombatRules default. Script calls (SetShootRange, SetShootPower, SetShootFrequency) override them.
struct CombatStats {
    float range = 0;     // world units a shot can reach
    float power = 0;     // health a hit takes from a person
    float interval = 0;  // seconds between shots
    float accuracy = -1; // 0 (wild) to 1 (never misses by aim)
    bool operator==(const CombatStats&) const = default;
};

struct UnitPrototype {
    // The unit's role number: the vehicle type of a vehicle, the person type of a person
    // (the VehicleType and PersonType numbers of the legacy script API). 0: none.
    std::int32_t type = 0;
    // How it moves (terrain class); Anything when the prototype does not say.
    MoverClass mover_class = MoverClass::Anything;
    // Seats for the crew and places for transported people (patients, prisoners);
    // -1 when no source gives a number.
    std::int32_t passengers = -1;
    std::int32_t transports = -1;
    std::vector<UnitDoor> doors;
    // Attached children in file order (Children, Wheels, Doors, Superstructures).
    std::vector<UnitChild> children;
    // The vehicle's wheels (`<Wheels>`): 0 for a thing that only counts as a vehicle (a standpipe,
    // an alarm panel).
    std::int32_t wheels = 0;
    // The names (lower case) of the prototype's `<animations>`: what HasAnimation finds.
    std::vector<std::string> animations;
    // The commands the prototype gives every object made from it (`<commands>`), in
    // the prototype's order: the order of the command bar (likely).
    std::vector<std::string> commands;
    // Object flags of the prototype (usable, coolable, carries equipment…), bit values as
    // the legacy ObjectFlag; scripts read them with GameObject::IsFlagSet.
    std::uint32_t object_flags = 0;
    // Equipment others can take from this unit (a vehicle's lockers, a hose box): Equipment bits.
    std::uint32_t carries = 0;
    // A hydrant: a hose can be connected to it.
    bool hydrant = false;
    // The prototype's `Collision` attribute: false for things that only mark a place (KH's
    // parking marker `pos_maker.e4p`), which nothing parks clear of.
    bool collision = true;
    // Hose connectors (a water tender's outlets), in prototype space; the index is the
    // connector's number.
    std::vector<Vec3> connectors;
    // Persons: role, service and resistances; unset for other prototypes.
    std::optional<PersonPrototype> person;
    // Shooting stats (OpenEmery extension); defaults come from the simulation's rules.
    CombatStats combat;

    bool flying() const { return mover_class == MoverClass::Airplane; }
    bool operator==(const UnitPrototype&) const = default;
};

} // namespace oe::model
