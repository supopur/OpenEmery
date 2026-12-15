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

#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::codec::legacy {

// The unit part of a prototype document (read_e4p). Passengers and transports are -1
// when the prototype gives 0 (most squad vehicles leave it to the catalogue).
model::UnitPrototype unit_prototype(const model::PropertyDocument& doc);

// Seats (space) and transport places (loadspace) of every vehicle of Specs/vehicles.xml,
// keyed by the prototype path in ASCII lower case. Fails if there is no <vehiclespecs>.
Result<std::unordered_map<std::string, std::pair<int, int>>> read_vehicle_seats(ByteView data);

// The unit part of every prototype the map places or spawns, of the catalogue's
// vehicles and of the `more` prototypes (units that can be called, crews), keyed by
// the prototype path in ASCII lower case, with seats the prototype leaves open taken
// from `seats`. Prototypes that cannot be read are left out.
std::unordered_map<std::string, model::UnitPrototype>
unit_prototypes(const FileReader& read, const model::Map& map,
                const std::unordered_map<std::string, std::pair<int, int>>& seats = {},
                const std::vector<std::string>& more = {});

} // namespace oe::codec::legacy
