#pragma once
// `oe-sim query-bench`: what spatial and route queries cost (docs/performance.md "Spatial
// queries").

#include "oe/sim/simulation.hpp"

namespace oe::simtool {

// Queries over 10,000 objects put at random on flat ground: the plan's budget is a radius
// query under 20 us.
int query_bench();
// The same queries, moves and route queries on a loaded map.
int query_bench(oe::sim::Simulation& sim);
int incident_profile(const model::Map& map, const sim::SimSetup& setup);
int incident_bench(oe::sim::Simulation& sim, int ticks);

} // namespace oe::simtool
