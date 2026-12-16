#pragma once
// Spatial queries over the world's index (`namespace OEQuery`; docs/sim.md "Spatial
// queries"). Reads only: nothing here changes the game.
//
// Distances are on the ground (x, y): height is ignored. An object is where its position
// is, however large it is. Results are ordered by distance, then by id, so that they do not
// depend on how the index happens to be laid out. Route queries are Simulation's
// (driving_distance, nearest_by_road), as they use its roads and walk grid.

#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace oe::sim {

class World;

// What a query looks for, as a bit mask.
enum QueryKinds : std::uint32_t {
    kQueryPersons = 1u << 0,
    kQueryVehicles = 1u << 1,
    kQueryHouses = 1u << 2, // houses and open houses
    kQueryObjects = 1u << 3,
    kQueryAllKinds = kQueryPersons | kQueryVehicles | kQueryHouses | kQueryObjects,
    kQueryHidden = 1u << 4, // hidden objects too (people in vehicles and houses among them)
};

struct QueryFilter {
    std::uint32_t kinds = kQueryAllKinds;
    std::int32_t owner = -1;      // a player number, 0 for nobody's; -1 for anyone's
    ObjectId exclude = kNoObject; // left out
    bool movers_only = false;     // only units that can move
    // Only objects with this tag (World::tags, a key id). 0, the id of a name the world has
    // never seen, matches nothing.
    std::optional<std::uint32_t> tag;
};

struct QueryHit {
    float distance_sq = 0; // on the ground, from the query's centre
    ObjectId id;
};

// Every match within `radius` of `center`. `out` is replaced (and keeps its memory).
void query_radius(const World& world, Vec3 center, float radius, const QueryFilter& filter,
                  std::vector<QueryHit>& out);
// How many there are, without listing them (and without allocating).
std::size_t query_count(const World& world, Vec3 center, float radius, const QueryFilter& filter);
// The `count` nearest matches within `max_radius`.
void query_nearest(const World& world, Vec3 from, float max_radius, const QueryFilter& filter,
                   std::size_t count, std::vector<QueryHit>& out);
// Every match inside the box, x and y only, ordered from the box's centre. The corners may
// come in any order.
void query_box(const World& world, Vec3 a, Vec3 b, const QueryFilter& filter, std::vector<QueryHit>& out);

// Nothing of the map's buildings and large objects stands between two points, seen from a
// person's height. Coarse: each is a circle inside its bounds, as high as its bounds;
// terrain is not looked at. Something that contains one of the points does not block.
bool line_of_sight(const World& world, Vec3 a, Vec3 b);

} // namespace oe::sim
