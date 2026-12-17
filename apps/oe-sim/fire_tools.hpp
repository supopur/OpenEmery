#pragma once
// oe-sim fire commands: a scenario runner for balancing fire, a cost benchmark and the
// parameter table (docs/fire.md, "Balancing").

#include "oe/model/map.hpp"
#include "oe/sim/simulation.hpp"

#include <string>
#include <vector>

namespace oe::simtool {

struct HoseSpec {
    sim::Agent agent = sim::Agent::WaterSpray;
    float flow = 3.333f;  // L/s or kg/s
    float start_s = 0.0f; // time to start applying on object #0
};

struct FireOptions {
    float seconds = 600;             // simulated time
    std::vector<std::string> ignite; // objects to set burning, by name
    int ignite_count = 0;            // or this many objects with fires, picked at random
    bool houses_only = false;        // pick only houses
    unsigned seed = 1;
    std::string params_file;         // "name = value" lines (FireParams::read_text)
    std::vector<std::string> params; // name=value overrides
    float wind_x = 1, wind_y = 0, wind_speed = 0;
    float rain = 0; // 0..1: rain falls from the start (docs/fire.md "Rain")
    float report = 30;               // seconds between progress lines
    bool traffic = false;
    bool no_lod = false;     // simulation LOD off (docs/sim.md "Simulation LOD")
    bool lod_camera = false; // a camera over the middle of the map, so far fires are coarse
    bool lod_corner = false; // ... or over a corner of it
    // fire-line: a row of objects (by material or prototype)
    std::string material = "HouseMiddle";
    std::string prototype;           // if non-empty, spawns real .e4p prototype instead of synthetic material
    int count = 10;
    float spacing = 1500;
    float inner = 0, outer = 0;      // 0: the prototype/material default
    std::vector<HoseSpec> hoses;
};

// Applies params_file and params to setup.fire.params; false (with a message) on error.
bool apply_fire_params(sim::SimSetup& setup, const FireOptions& o);

// Sets fires on the map and reports how they develop and spread.
int fire_run(const model::Map& map, sim::SimSetup setup, const FireOptions& o);
// Many fires at once on the map: the cost of fire per tick.
int fire_bench(const model::Map& map, sim::SimSetup setup, const FireOptions& o);
// A row of objects (of one material or prototype), the first set burning: flashover,
// spread, burnout and extinguishing milestones.
int fire_line(sim::SimSetup setup, const FireOptions& o);
// Prints the parameters: as "name = value" text, or as a Markdown table.
int fire_params(bool markdown);

} // namespace oe::simtool
