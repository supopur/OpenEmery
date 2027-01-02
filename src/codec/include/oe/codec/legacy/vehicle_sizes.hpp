#pragma once
// Sizes of vehicle prototypes, for the simulation: from each prototype's own model.

#include "oe/core/bytes.hpp"
#include "oe/core/math.hpp"
#include "oe/model/map.hpp"

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace oe::codec::legacy {

// Reads a file by its virtual path ("mod:Models/...") or nullopt.
using FileReader = std::function<std::optional<Bytes>(const std::string& path)>;

// Bounds, in model space, of a prototype's own model (its ModelName; child
// prototypes are left out). nullopt if the prototype or its model cannot be read.
std::optional<Aabb> prototype_model_bounds(const FileReader& read, const std::string& prototype_path);

struct VehicleFootprints {
    std::unordered_map<std::string, std::pair<float, float>> sizes;
    std::unordered_map<std::string, std::pair<float, float>> centers;
};

// Length (along the model's x axis, which the map's rotation turns to the
// heading), width (y), and local XY centre offset of every vehicle prototype
// the map places or spawns, keyed by the prototype path in ASCII lower case.
VehicleFootprints vehicle_footprints(const FileReader& read, const model::Map& map);

std::unordered_map<std::string, std::pair<float, float>> vehicle_sizes(const FileReader& read,
                                                                        const model::Map& map);

} // namespace oe::codec::legacy
