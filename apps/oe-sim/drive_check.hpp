#pragma once
// `oe-sim drive-check`: stages chases on a map's streets and measures how the cars drive
// (docs/sim.md "Debugging traffic").

#include "oe/model/map.hpp"
#include "oe/sim/simulation.hpp"

#include <cstdint>
#include <string>

namespace oe::simtool {

struct DriveCheckOptions {
    int runs = 8;
    float seconds = 90;
    std::uint32_t seed = 1;
    std::string getaway;  // prototype of the car on the run; empty: a civilian car the map places
    std::string police;   // prototype of the pursuer; empty: a police car the map places, else the same
    bool traffic = false; // the map's spawn points run too
    bool verbose = false; // a line per second of each run
    int only = -1;        // >= 0: only this run (the earlier ones still pick their streets)
    std::string trace;    // "car" or "police": print that vehicle's route searches and, when it
                          // stands, its route and what is around it
    // "x,y,degrees": the getaway starts there (one run), as a play log's `path:` line gives it;
    // the police 650 behind it, or at `police_at` if that is given.
    std::string at, police_at;
};

int drive_check(const model::Map& map, sim::SimSetup setup, const DriveCheckOptions& o);

} // namespace oe::simtool
