#pragma once
// What the pathfinder did for one watched unit, for the debug view (docs/debug-hud.md
// "Pathfinding"). Recording only: it never changes what the simulation does, and nothing is
// recorded unless Simulation::trace_path named a unit.

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"
#include "oe/sim/nav_mesh.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace oe::sim {

enum class PathPlanner : std::uint8_t { Walk, Vehicle, MapPath, Air, Escape }; // Escape: a getaway's road route

// One route search.
struct PathPlan {
    std::uint32_t serial = 0; // grows with every plan recorded
    std::uint64_t tick = 0;
    PathPlanner planner = PathPlanner::Walk;
    bool ok = false;
    Vec3 from, target;
    std::vector<std::string> log;     // the decisions, in order
    std::vector<Vec3> explored;       // grid cells or road nodes expanded, at most kMaxExplored
    std::uint32_t explored_total = 0; // how many there were before sampling
    std::vector<Vec3> raw;            // the search's own result, before it was shortened
    std::vector<Vec3> route;          // what the unit was given
    float milliseconds = 0;
};

// Another vehicle near the watched one.
struct PathBox {
    ObjectId id;
    Vec3 position;
    float heading = 0, length = 0, width = 0;
    float height = 0; // from position.z up; 0: only the rectangle on the ground
};

// The watched unit now.
struct PathLive {
    bool exists = false; // it is a mover
    bool vehicle = false;
    Vec3 position;
    float heading = 0, speed = 0;
    float length = 0, width = 0; // vehicles: the footprint; 0 for people
    float radius = 0;            // of the object, on the ground
    std::uint32_t next = 0;      // route point being driven or walked to
    std::vector<Vec3> route;
    // What holds a vehicle up (docs/sim.md, "Vehicles").
    ObjectId blocker;
    float gap = -1; // free length ahead to a vehicle in the way; -1: none
    float lane_offset = 0;
    float blocked_time = 0, jam_time = 0;
    float overtake_time = 0, reverse_time = 0, ghost_time = 0;
    bool phasing = false, backing = false, queued = false;
    // Vehicles: the local planner and the stuck timers (docs/sim.md "Vehicles: local driving").
    float lane_target = 0, lane_free = -1; // lane_free: free way along the lane; -1: none known
    float stall_time = 0, recovery_delay = 0, yield_time = 0;
    std::int32_t gear = 0;     // of the leg being driven: 1 forwards, -1 reverse, 0 steered
    std::uint8_t action = 0;   // the front action: Action::Type + 1, 0 none
    bool chasing = false;      // in a chase (pursuer or getaway)
    // Whether a short step forwards / backwards would be refused now, and by what: the vehicle's
    // id, kNoObject for a building or prop. 0 free, 1 refused.
    bool forward_refused = false, back_refused = false;
    ObjectId forward_by, back_by;
    float cell_size = 0;             // of the walk grid; 0: no grid
    std::vector<NavMesh::DebugTriangle> polygons;
    std::vector<Vec3> blocked_cells; // centres of the cells around it that it may not enter
    std::vector<PathBox> others;     // vehicles near it
    std::vector<PathBox> obstacles;  // buildings and props near it that vehicles drive round
};

inline constexpr std::size_t kMaxExplored = 6000;
inline constexpr std::size_t kMaxTracedPlans = 8;

} // namespace oe::sim
