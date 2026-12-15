#pragma once
// Unit data of the original game: the unit part of prototypes (.e4p TaskType,
// TerrainClass, NumPassengers, NumTransports, door children) and the seats of the
// vehicle catalogue (Specs/vehicles.xml space and loadspace). Field mapping:
// docs/sim.md, "Unit prototypes".

#include "oe/codec/legacy/vehicle_sizes.hpp" // FileReader
#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/map.hpp"
#include "oe/model/property_tree.hpp"
#include "oe/model/unit.hpp"

#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace oe::codec::legacy {

// The unit part of a prototype document (read_e4p). Passengers and transports are -1
// when the prototype gives 0 (most squad vehicles leave it to the catalogue).
model::UnitPrototype unit_prototype(const model::PropertyDocument& doc);

// The traits a map gives a placed person, from its record's raw block
// (docs/formats/e4m.md, "Person traits"); nullopt for other objects and malformed records.
std::optional<model::PersonTraits> person_traits(const model::MapObject& object);

// Seats (space) and transport places (loadspace) of every vehicle of Specs/vehicles.xml,
// keyed by the prototype path in ASCII lower case. Fails if there is no <vehiclespecs>.
Result<std::unordered_map<std::string, std::pair<int, int>>> read_vehicle_seats(ByteView data);

// The unit part of every prototype the map places or spawns, keyed by the prototype
// path in ASCII lower case, with seats the prototype leaves open taken from `seats`.
// Prototypes that cannot be read are left out.
std::unordered_map<std::string, model::UnitPrototype>
unit_prototypes(const FileReader& read, const model::Map& map,
                const std::unordered_map<std::string, std::pair<int, int>>& seats = {});

} // namespace oe::codec::legacy
