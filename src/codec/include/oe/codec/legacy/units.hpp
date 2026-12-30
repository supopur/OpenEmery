#pragma once
// Unit data of the original game: the unit part of prototypes (.e4p TaskType,
// TerrainClass, NumPassengers, NumTransports, door children) and the seats of the
// vehicle catalogue (Specs/vehicles.xml space and loadspace). Field mapping:
// docs/sim.md, "Unit prototypes".

#include "oe/codec/legacy/vehicle_sizes.hpp" // FileReader
#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/animation.hpp"
#include "oe/model/compat.hpp"
#include "oe/model/map.hpp"
#include "oe/model/mesh.hpp"
#include "oe/model/property_tree.hpp"
#include "oe/model/prototype_data.hpp"
#include "oe/model/jump_pad.hpp"
#include "oe/model/unit.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::codec::legacy {

struct EquipmentProfiles {
    model::JumpPadProfile jump_pad;
    model::PersonActionTimes actions;
};
EquipmentProfiles equipment_profiles(const FileReader& read, const std::string& deployed,
                                     const std::string& folded);
model::JumpPadProfile jump_pad_profile(const FileReader& read, const std::string& deployed,
                                       const std::string& folded);

// Runtime only. A named object inside an open house is a script target in its own right.
void place_house_controls(const FileReader& read, model::Map& map);

// Whether a prototype with this Name is a hydrant (legacy GameObject::IsHydrant). The
// prototypes carry no flag for it; the hydrants of the base game and the mods are named
// "Hydrant 1", "Hydrant 2", "Hydrant 2 open", while "Hydrant Sign" and "Hydrantenschild"
// are signs (likely: docs/formats/e4p.md, "Unit data").
bool is_hydrant_name(std::string_view name);

// Stock campaign dispatch loop by VehicleType. Empty for unverified assignments.
std::string_view campaign_siren(std::int32_t vehicle_type);

// The object flag for a single equipment item, or zero if it has no locker flag.
std::uint32_t equipment_flag(model::Equipment item);

struct PrototypeFlag {
    const char* group;
    const char* label;
    std::uint32_t mask;
};

// Known prototype object flag bits in display order.
std::span<const PrototypeFlag> prototype_flags();

// The unit part of a prototype document (read_e4p): also object flags, carried
// equipment, hose connectors and whether it is a hydrant. Passengers and transports are -1
// when the prototype gives 0 (most squad vehicles leave it to the catalogue).
model::UnitPrototype unit_prototype(const model::PropertyDocument& doc);

// The prototype's own `Name` ("06_23_01"; mods name a vehicle's siren sound after it), or "".
std::string prototype_name(const model::PropertyDocument& doc);

// OpenEmery extension: the picture behind the unit's name in the new interface, a path without a device
// ("OpenEmery/Liveries/north.png"), or "" for that of its service (docs/formats/e4p.md).
inline constexpr const char* kLiveryKey = "OELivery";
std::string prototype_livery(const model::PropertyDocument& doc);

// The traits a map gives a placed person, from its record's raw block
// (docs/formats/e4m.md, "Person traits"); nullopt for other objects and malformed records.
std::optional<model::PersonTraits> person_traits(const model::MapObject& object);

// Seats (space) and transport places (loadspace) of every vehicle of Specs/vehicles.xml,
// keyed by the prototype path in ASCII lower case. Fails if there is no <vehiclespecs>.
Result<std::unordered_map<std::string, std::pair<int, int>>> read_vehicle_seats(ByteView data);

// Nominal speed of every vehicle of Specs/vehicles.xml, keyed by prototype path in ASCII lower case.
Result<std::unordered_map<std::string, int>> read_vehicle_speeds(ByteView data);

// Whether each person clip of Specs/animationinfo.xml loops (mode 1) or plays once (mode 0),
// keyed by the clip name in ASCII lower case (docs/formats/vmo.md). An entry without a mode
// loops and a missing or invalid speed means normal playback. Fails if there is no <animationinfo>.
Result<std::unordered_map<std::string, model::ClipPlayback>> read_clip_playback(ByteView data);

// The unit part of every prototype the map places or spawns, of the catalogue's
// vehicles and of the `more` prototypes (units that can be called, crews), and of placed
// objects and houses that have flags, connectors or doors, or are hydrants, keyed by the
// prototype path in ASCII lower case, with seats the prototype leaves open taken from
// `seats`. Prototypes that cannot be read are left out.
std::unordered_map<std::string, model::UnitPrototype>
unit_prototypes(const FileReader& read, const model::Map& map,
                const std::unordered_map<std::string, std::pair<int, int>>& seats = {},
                const std::vector<std::string>& more = {}, const model::RotorAnimations& rotor = {});

// Everything of one prototype, for units made while the game runs: scripts name
// prototypes the map and the catalogue do not. Seats as for unit_prototypes. Empty parts
// for what cannot be read.
model::PrototypeData prototype_data(const FileReader& read, const std::string& path,
                                    const std::unordered_map<std::string, std::pair<int, int>>& seats = {},
                                    const model::RotorAnimations& rotor = {});

struct InteriorMesh {
    model::Mesh mesh;
    bool walkable = true;
};

// Prototype-local floor and wall meshes of an open-house prototype (for interior navigation).
std::vector<InteriorMesh> open_house_meshes(const FileReader& read, const model::PropertyDocument& doc);

// Whether the model file is the floor of an open house, by its folder and name. Maps lay decals on them.
bool is_open_house_floor(std::string_view model_path);

} // namespace oe::codec::legacy
