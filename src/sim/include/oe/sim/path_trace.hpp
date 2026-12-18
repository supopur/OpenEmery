#pragma once
// What the pathfinder did for one watched unit, for the debug view (docs/debug-hud.md
// "Pathfinding"). Recording only: it never changes what the simulation does, and nothing is
// recorded unless Simulation::trace_path named a unit.

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace oe::sim {

enum class PathPlanner : std::uint8_t { Walk, Vehicle, MapPath, Air };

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
    float cell_size = 0;             // of the walk grid; 0: no grid
    std::vector<Vec3> blocked_cells; // centres of the cells around it that it may not enter
    std::vector<PathBox> others;     // vehicles near it
    std::vector<PathBox> obstacles;  // buildings and props near it that vehicles drive round
};

inline constexpr std::size_t kMaxExplored = 6000;
inline constexpr std::size_t kMaxTracedPlans = 8;

} // namespace oe::sim
