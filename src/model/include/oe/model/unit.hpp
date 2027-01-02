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
    kEquipDemoSign01 = 1u << 20,
    kEquipDemoSign02 = 1u << 21,
    kEquipDemoSign03 = 1u << 22,
};

struct UnitDoor {
    Vec3 position; // in prototype space (x forward, y left, z up)
    DoorUse use = DoorUse::None;
    bool entrance = false; // the entrance of a building
    std::string name{};    // child name (scoped by attachment when from a child prototype)
    std::string attachment{}; // folded root child name when contributed by an attachment, else ""
    std::int32_t id = 0, group = 0; // stable child ID, zero group means an independent leaf
    Vec3 front{1, 0, 0}; // door-local forward axis in prototype space
    bool initially_locked = false; // interior door, independent of the building entrance flag
    bool operator==(const UnitDoor&) const = default;
};

// An attached child prototype of a unit (Children, Wheels, Doors, Superstructures): what
// GameObject::HasChild, SetChildEnabled and GetChildPosition address.
struct UnitChild {
    std::string name{};
    std::int32_t id = 0;     // the child's ID (its index in the list when the prototype gives none)
    Vec3 position{};         // in prototype space
    bool instantiate = true; // made with the object (**likely**: enabled from the start)
    // Functional capabilities contributed by this attached prototype (and its nested children)
    // while active on the parent vehicle.
    std::uint32_t carries = 0;
    std::vector<std::string> commands{};
    std::string siren{};
    std::int32_t hose_size = 0;
    std::int32_t water_direction = -1;
    bool mesh = false; // a named mesh node, independent of optional attachment IDs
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

// Distances in world units, angles in radians. X/Z vectors in the vertical
// plane of the boom at rest. A zero return link describes a straight ladder.
struct AerialRig {
    float pivot = 0, shoulder = 0, height = 0;
    float boom = 0, rise = 0, extension = 0, jib = 0, bend = 0;
    float floor_x = 0, floor_z = 0, elevation_limit = 0, jib_limit = 0;
    float max_radius = 0, max_height = 0, half_depth = 0, half_width = 0;
    float front = 0, rear = 0, spread = 0, foot = 0, stroke = 0, lift = 0;
    float monitor_flow = 0, nozzle_x = 0, nozzle_z = 0, inlet = 0;
    bool operator==(const AerialRig&) const = default;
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
    std::optional<Vec3> jumppad_target; // local landing point for a jump pad
    float jumppad_heading = 0; // local yaw of the deployed cushion
    const UnitDoor* entrance_door() const {
        for (const auto& d : doors) {
            if (d.entrance && d.attachment.empty()) return &d;
        }
        return nullptr;
    }
    const UnitDoor* house_door(std::int32_t id) const {
        for (const auto& d : doors) {
            if (id > 0 && d.id == id && d.attachment.empty()) return &d;
        }
        return nullptr;
    }
    bool has_ground_entrance() const {
        const auto* d = entrance_door();
        return !d || d->position.z < 100;
    }
    // Attached children in file order (Children, Wheels, Doors, Superstructures).
    std::vector<UnitChild> children;
    // The vehicle's wheels (`<Wheels>`): 0 for a thing that only counts as a vehicle (a standpipe,
    // an alarm panel).
    std::int32_t wheels = 0;
    // Unit speed from unit.xml `<speed value="..." />` or Specs/vehicles.xml `speed="..."` (0: default).
    float speed = 0;
    // Longest active rotor clip in seconds. Zero if the model has no matching timeline.
    float rotor_start_seconds = 0, rotor_stop_seconds = 0;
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
    std::string label; // prototype display name, independent of file and placement names
    bool jumppad = false; // a deployed cushion, including one placed directly on a map
    // Terrain type for walking onto this object's normal surface.
    std::string surface_terrain;
    // The prototype's `Collision` attribute: false for things that only mark a place (KH's
    // parking marker `pos_maker.e4p`), which nothing parks clear of.
    bool collision = true;
    // Floor placement mode (`Placement` in .e4p): 0 = none, 1..4 = floor-aligned, 5 = physics,
    // 6 = custom placement. Applied when a script moves a newly spawned object until overridden.
    std::int32_t placement = 0;
    // Hose connectors (a water tender's outlets), in prototype space; the index is the
    // connector's number.
    std::vector<Vec3> connectors;
    // Persons: role, service and resistances; unset for other prototypes.
    std::optional<PersonPrototype> person;
    // Shooting stats (OpenEmery extension); defaults come from the simulation's rules.
    CombatStats combat;
    // Optional siren sound path authored on the prototype (or contributed by an active child).
    std::string siren;
    // Relative voice bank for spoken orders. Empty for units without a voice.
    std::string command_voice;
    // Names of the light groups of a vehicle and its parts that start on (light sidecar or native
    // prototype), sorted. What OELights::HasGroup finds.
    std::vector<std::string> light_groups;
    // Ids of the rotating beacons, as OELights names them ("c0/name" on an attached part), sorted.
    std::vector<std::string> beacons;

    bool flying() const { return mover_class == MoverClass::Airplane; }
    std::optional<AerialRig> aerial;
    bool operator==(const UnitPrototype&) const = default;
};

} // namespace oe::model
