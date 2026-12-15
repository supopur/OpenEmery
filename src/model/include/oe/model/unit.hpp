#pragma once
// Unit data of a prototype: what the simulation needs to move units, seat people in
// vehicles and find the points where people work at an object (doors, entrances).
//
// Format-free: the legacy codec fills it from the prototype (.e4p) and from the
// vehicle catalogue (Specs/vehicles.xml). Field mapping: docs/sim.md, "Unit prototypes".

#include "oe/core/math.hpp"
#include "oe/model/terrain_types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace oe::model {

// What a door is used for.
enum class DoorUse : std::uint8_t {
    None = 0,
    Equipment = 1, // where equipment is taken out
    Person = 2,    // where the crew gets in and out
    Special = 3,   // rear doors (stretchers, prisoners, dogs)
};

struct UnitDoor {
    Vec3 position; // in prototype space (x forward, y left, z up)
    DoorUse use = DoorUse::None;
    bool entrance = false; // the entrance of a building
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
    // The commands the prototype gives every object made from it (`<commands>`), in
    // the prototype's order: the order of the command bar (likely).
    std::vector<std::string> commands;

    bool flying() const { return mover_class == MoverClass::Airplane; }
    bool operator==(const UnitPrototype&) const = default;
};

} // namespace oe::model
