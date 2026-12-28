#pragma once
// From the roads a mapper drew to what the game understands: streets for ordered vehicles, exact paths
// with spawn points for the traffic, stop lines, parking bays, and the rules of the junctions.

#include "oe/model/map.hpp"
#include "oe/roads/geometry.hpp"

namespace oe::roads {

Ground ground_of(const model::Heightfield& terrain);

// Adds the entities to the map, made anew from `map.roads` each time a map is loaded. The network
// itself stays, for the picture. Does nothing on a map without roads.
void expand(model::Map& map);

// The names the game knows a junction's things by (docs/sim.md "Traffic lights").
std::string stop_line_name(std::uint32_t node, std::size_t arm);
std::string lamp_name(std::uint32_t node, std::size_t arm, float green);

} // namespace oe::roads
