#pragma once
// RoadGraph: the street network of a map, for vehicles.
//
// The map draws streets as centre lines with a width per segment (Street
// entities, docs/formats/e4m.md). They meet in three ways, all turned into graph
// nodes here: a street ends on or beside another street (a T junction), two
// streets cross (a crossroads; only where they are at the same height, so bridges
// stay apart), or two street ends meet. Streets that run mostly over water are
// waterways, kept apart from the roads.
//
// Routes are found with A* on the graph, from and to the nearest point of the
// network, and come back as centre-line points with the road width at each.

#include "oe/core/math.hpp"
#include "oe/model/map.hpp"
#include "oe/sim/leg_lanes.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace oe::sim {

class NavGrid;

// Half the width of a street (kerb to centre line), from the value the map stores
// per segment. The stored value is most likely the distance from the centre line to
// the middle of each lane, so the road is twice as wide (docs/formats/e4m.md,
// "Streets"). This is the one place that reads it.
inline float street_half_width(float stored) {
    return stored > 0 ? 2 * stored : 0.0f;
}

struct RoadEdge {
    std::uint32_t a = 0, b = 0; // nodes
    float length = 0;           // on the ground
    float half_width = 0;
    std::uint32_t street = 0;   // index of the street (in the order the map lists them)
    bool water = false;         // a waterway
    std::uint32_t rules = 0xffffffffu; // in RoadGraph::rules(): a street of the road network, from a to b
};

struct RoutePoint {
    Vec3 position;
    float half_width = 0; // of the road from this point to the next
    LegLanes lanes = {};  // on it
};

// Reused buffers of a route search; one per thread.
struct RouteScratch {
    std::vector<float> cost;
    std::vector<std::uint32_t> parent; // node reached from (kNone for the start)
    std::vector<std::uint32_t> stamp;
    std::uint32_t generation = 0;
    std::vector<std::pair<float, std::uint32_t>> open;
    std::vector<std::uint32_t> nodes;
};

class RoadGraph {
  public:
    static constexpr std::uint32_t kNone = 0xffffffffu;

    struct Options {
        float join_distance = 60;    // street ends this close to another street join it
        float level_tolerance = 150; // crossings and joins only between heights this close
        const NavGrid* grid = nullptr; // tells waterways (mostly over water cells) from roads
    };

    // A point on the network.
    struct Place {
        std::uint32_t edge = kNone;
        float t = 0;      // along the edge from a (0) to b (1)
        Vec3 point;       // on the centre line
        float distance = 0; // on the ground, from the point asked about
    };

    RoadGraph() = default;
    static RoadGraph build(const model::Map& map, const Options& options);
    static RoadGraph build(const model::Map& map) { return build(map, Options{}); }

    const std::vector<Vec3>& nodes() const { return nodes_; }
    const std::vector<RoadEdge>& edges() const { return edges_; }
    const std::vector<model::MapRoadRules>& rules() const { return rules_; }
    // The lanes of an edge as driven from its node a (`forward`) or b.
    LegLanes lanes(const RoadEdge& e, bool forward) const;
    std::size_t streets() const { return streets_; }
    std::size_t crossings() const { return crossings_; } // nodes made where streets cross
    std::size_t joins() const { return joins_; }         // street ends joined to another street
    // Connected parts of the road (not waterway) network.
    std::size_t components() const;
    // The edges meeting at a node.
    std::span<const std::uint32_t> edges_at(std::uint32_t node) const {
        return {adjacent_.data() + first_[node], adjacent_.data() + first_[node + 1]};
    }

    // The nearest point of the roads (or waterways) within `max_distance`, or nullopt. With a
    // `heading` (radians; NaN: none) an edge along it wins over a crossing one up to 80 units
    // nearer (a vehicle in a junction belongs to the street it drives on). With `by_level`
    // (p lies at a bridge and its z is known) streets over or under it count much farther.
    std::optional<Place> nearest(Vec3 p, bool water, float max_distance,
                                 float heading = std::numeric_limits<float>::quiet_NaN(),
                                 bool by_level = false) const;

    // Shortest route along the network from one place to another: `from.point`, the
    // nodes in between, `to.point`. False if they are not connected. Does not
    // allocate once the scratch buffers and `out` have grown.
    // With a `start_heading` (radians; NaN: none), leaving through the end of the start edge
    // that lies behind costs half the straight-line distance extra, capped at kUTurnCost.
    bool find_route(const Place& from, const Place& to, RouteScratch& scratch, std::vector<RoutePoint>& out,
                    float start_heading = std::numeric_limits<float>::quiet_NaN(),
                    std::vector<std::uint32_t>* expanded = nullptr, // debug view: the nodes
                    const std::vector<std::uint32_t>* closed = nullptr, // edges not to take
                    std::uint32_t not_out = kNone,       // node the start's edge is not left by
                    std::uint32_t not_in = kNone,       // node the goal's edge is not entered by
                    float against = 8, // how many times longer a one-way street counts the wrong way
                    const std::vector<std::uint8_t>* shut = nullptr, // by edge: who it is closed for
                    std::uint8_t who = 0) const;                     // and who asks (closed: shut & who)
    static constexpr float kUTurnCost = 3000; // about a three-point turn's time, driven

  private:
    void index_edges();

    std::vector<Vec3> nodes_;
    std::vector<RoadEdge> edges_;
    std::vector<model::MapRoadRules> rules_;
    std::vector<std::uint32_t> first_; // per node: start of its edges in adjacent_ (CSR)
    std::vector<std::uint32_t> adjacent_;
    std::size_t streets_ = 0, crossings_ = 0, joins_ = 0;

    // Edges by area, for nearest().
    float bucket_size_ = 1024;
    Vec2 bucket_origin_;
    std::uint32_t buckets_x_ = 0, buckets_y_ = 0;
    std::vector<std::uint32_t> bucket_first_;
    std::vector<std::uint32_t> bucket_edges_;
};

} // namespace oe::sim
