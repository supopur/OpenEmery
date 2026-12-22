#pragma once
// Fire data of the original game: Specs/materials.xml, the fire parts of prototypes
// (.e4p FireChild nodes, Material, SmokeLevelDuration) and the FireObjects of maps.
// Field mapping: docs/fire.md, "Materials" and "Fire children".

#include "oe/codec/legacy/vehicle_sizes.hpp" // FileReader
#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/fire_data.hpp"
#include "oe/model/map.hpp"
#include "oe/model/property_tree.hpp"

#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::codec::legacy {

// Reads Specs/materials.xml. Fails only if there is no <Materials> element; a
// value that is not a number reads as 0, and the result counts such values.
struct FireMaterialsResult {
    model::FireMaterials materials;
    std::size_t bad_values = 0; // attributes missing or not numbers
};
Result<FireMaterialsResult> read_fire_materials(ByteView data);

// The fire part of a prototype document (read_e4p). Prototypes without a <Prototype>
// node give an empty FirePrototype.
model::FirePrototype fire_prototype(const model::PropertyDocument& doc);

// The fire part of every prototype the map places or spawns, keyed by the prototype
// path in ASCII lower case. Prototypes that cannot be read are left out.
std::unordered_map<std::string, model::FirePrototype> fire_prototypes(const FileReader& read,
                                                                      const model::Map& map);

// Resolve placed fire child IDs to (map object index, prototype child index).
std::vector<std::pair<std::size_t, std::size_t>> initial_fires(
    const model::Map& map, const std::unordered_map<std::string, model::FirePrototype>& prototypes);

// The map's own FireObjects with their position and radii (from the record's
// header, docs/formats/e4m.md). Records whose header cannot be decoded are skipped.
std::vector<model::MapFireObject> map_fire_objects(const model::Map& map);

} // namespace oe::codec::legacy
