#pragma once
// Joint scenes in the simulation (model::SceneDef; docs/sim.md "Joint scenes"): the state of a
// running scene and what clients are told. All times are simulation seconds. `vehicle` in the
// names below is whatever the scene works on (model::SceneDef::on): a vehicle, person, object or
// house. Parts are taken off vehicles only.
//
// The rest of the interface, in commands.hpp and simulation.hpp:
//   cmd::JoinScene { ObjectId object; std::string scene; ObjectId vehicle; }  (object: the person)
//   cmd::CancelScene { ObjectId vehicle; }
//   Simulation::set_scenes(std::vector<model::SceneDef>)
//   const std::vector<model::SceneDef>& Simulation::scenes() const
//   const model::SceneDef* Simulation::find_scene(std::string_view name) const
//   const char* Simulation::scene_refusal(std::string_view scene, ObjectId vehicle, ObjectId person) const
//       (nullptr: the person can join)
//   const SceneRun* Simulation::scene_run(ObjectId vehicle) const
//   bool Simulation::scene_done(ObjectId vehicle, std::string_view scene) const
//   const VehicleParts* Simulation::removed_parts(ObjectId vehicle) const
//   Snapshot::vehicle_parts, Snapshot::scene_actors (both sorted by id)
//   OEEvent names, object the one worked on: "ScenePhase", "SceneEvent", "SceneDone", "SceneCancelled"

#include "oe/core/math.hpp"
#include "oe/model/scene.hpp"
#include "oe/sim/ids.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace oe::sim {

// A scene being joined or running on a vehicle (server only).
struct SceneRun {
    ObjectId vehicle;
    std::string scene;
    std::vector<ObjectId> actors; // by role (SceneDef::roles); kNoObject: free
    std::vector<Vec3> stations;   // by role: where each stood at the start of this phase, world
    std::uint8_t phase = 0;
    bool walking = true;    // waiting for all roles to be filled and in place
    double phase_start = 0; // when not walking
    Vec3 origin;            // the vehicle's position and heading when the scene started
    float heading = 0;
};

// A part taken off a vehicle. A client draws the vehicle's own part instance, placed as on a
// vehicle at base_position/base_rotation, then moved by the offset and turned by the heading
// (about the vertical through the part's middle), both interpolated by
// clamp((time - start) / seconds, 0, 1). With `lay` it also turns flat along the way and ends
// with its lowest point at `ground`.
struct RemovedPart {
    std::string name; // ScenePart::name
    model::ScenePart::Kind kind = model::ScenePart::Kind::Door;
    std::int32_t door = 0; // Kind::Door: the door's child ID (assets Part::door)
    std::string child;     // Kind::Child: the attachment's name, ASCII lower case
    float height = 0;      // Kind::Roof: ScenePart::height
    Vec3 base_position;    // the vehicle when the part came off
    Mat3 base_rotation;
    Vec3 from_offset, to_offset; // world axes, from the part's place on the vehicle
    float from_heading = 0, to_heading = 0; // radians, added to the part's own
    float ground = 0;                       // world z where it lands (lay)
    double start = 0;
    float seconds = 0; // 0: at `to`
    bool lay = false;
    // It tips over its lower outer edge, away from the vehicle, and lands flat at `ground`;
    // `to_offset` equals `from_offset` (only the client knows the part's size).
    bool fall = false;
    bool operator==(const RemovedPart&) const = default;
};

struct VehicleParts { // Snapshot::vehicle_parts
    ObjectId id;      // the vehicle
    std::vector<RemovedPart> parts;
    bool operator==(const VehicleParts&) const = default;
};

// A person in a running phase (Snapshot::scene_actors): the clip to sample at `time - start`,
// looping or holding as the clip says.
struct SceneActor {
    ObjectId id;
    std::uint32_t clip = 0; // index into Snapshot::animation_names; 0: idle
    double start = 0;
    bool operator==(const SceneActor&) const = default;
};

} // namespace oe::sim
