#pragma once
// Ways through the lanes from one gate of the map to another.

#include "oe/roads/layout.hpp"

#include <vector>

namespace oe::roads {

struct RouteLeg {
    std::uint32_t lane = 0;      // in Layout::lanes
    float from = 0, to = 0;      // lengths along it; the next leg goes on in its neighbour if it is not its end
};
struct Route {
    std::uint32_t from = 0, to = 0; // nodes
    std::vector<RouteLeg> legs;
    // As driven: `limits` (world units a second) and `passes` (MapRoadRules) for each leg to the next point.
    std::vector<Vec3> points;
    std::vector<float> limits, passes;
};
struct WalkRoute {
    std::uint32_t from = 0, to = 0;
    std::vector<Vec3> points;
};

// Whether ordinary vehicles of that kind may use a lane (a bus also uses car lanes).
bool may_drive(const model::RoadNetwork& roads, const LaneRun& lane, bool bus);
// The quickest way from a gate to every other gate that can be reached. The gate's lanes take turns.
std::vector<Route> routes_from(const model::RoadNetwork& roads, const Layout& layout, std::uint32_t junction,
                               bool bus);
std::vector<WalkRoute> walks_from(const model::RoadNetwork& roads, const Layout& layout, std::uint32_t junction);

} // namespace oe::roads
