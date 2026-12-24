#pragma once
// `oe-sim trip-check`: gives vehicles ordinary drive orders between random places of a map and
// measures how they get there (docs/sim.md "Debugging traffic").

#include "oe/model/map.hpp"
#include "oe/sim/simulation.hpp"

#include <cstdint>
#include <string>

namespace oe::simtool {

struct TripCheckOptions {
    int trips = 40;
    std::uint32_t seed = 1;
    std::string vehicle;  // prototype; empty: the vehicles the map places, in turn
    bool traffic = false; // the map's spawn points run too
    bool siren = false;   // lights and siren
    bool strict = false;  // without the "unstuck" setting: nothing drives through anything
    bool verbose = false; // with `only`: a line every half second
    int only = -1;        // >= 0: only this trip (the earlier ones still pick their places)
};

int trip_check(const model::Map& map, sim::SimSetup setup, const TripCheckOptions& o);

} // namespace oe::simtool
