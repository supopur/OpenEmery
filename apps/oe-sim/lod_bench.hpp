#pragma once

namespace oe::simtool {

// What the simulation LOD saves on a large synthetic map (docs/performance.md "Simulation LOD"):
// the same traffic, people and fires run with LOD off and on. Needs no game data.
struct LodBenchOptions {
    int ticks = 1200;
    unsigned seed = 1;
    int size = 4;          // side of the map in units of 32,768 (the size of KH)
    int vehicles = 3000;
    int persons = 4000;
    int fires = 1500;      // crates, a tenth of them lit at the start
    int units = 4;         // units a player owns (interests besides the camera)
    bool only_on = false;  // skip the LOD-off run
};

int lod_bench(const LodBenchOptions& options);

} // namespace oe::simtool
