#pragma once
// The shape of a road network: where every segment ends at its junctions, how the junctions are
// controlled, and the lanes with the ways through the junctions that join them.

#include "oe/model/road.hpp"
#include "oe/roads/geometry.hpp"
#include "oe/roads/lanes.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::roads {

inline constexpr std::uint32_t kNone = 0xffffffffu;

// Where the strips of a segment lie: offsets from its curve, positive to the right, in world units.
// The curve runs between the two directions, so that a change to the lanes of one leaves the other where it
// is; on a one-way road along the middle between the kerbs.
struct Section {
    std::vector<float> edges; // strips + 1: strip i lies between edges[i] and edges[i + 1]
    float kerb_left = 0, kerb_right = 0;

    static Section of(std::span<const model::RoadLane> lanes);
    float left() const { return edges.front(); }
    float right() const { return edges.back(); }
    float middle(std::size_t strip) const { return (edges[strip] + edges[strip + 1]) / 2; }
};

struct SegmentShape {
    std::uint32_t id = 0;
    Line line; // from node a to node b
    Section section;
    float start = 0, end = 0;           // the part between the junctions, as lengths along `line`
    float mark_start = 0, mark_end = 0; // the same without crossings and stop lines
    float lane_start = 0, lane_end = 0; // the same to where vehicles wait to merge
    bool lifted = false;                // it does not lie on the ground
    float z_a = 0, z_b = 0;             // heights of the ends of a lifted one
};

// A segment at a junction, seen from the junction outwards.
struct Arm {
    std::uint32_t segment = 0;     // id
    std::uint32_t shape = 0;       // in Layout::segments
    bool at_a = true;              // the segment's node a is here
    bool single = false;           // hangs on a lane of another arm
    float angle = 0;               // of the way out, radians
    float trim = 0;                // where the junction ends, along the arm
    float stop = 0;                // where vehicles stop
    float kerb_left = 0, kerb_right = 0, outer_left = 0, outer_right = 0; // distances from the curve
    int lanes_in = 0, lanes_out = 0;
    model::ApproachRule rule = model::ApproachRule::Auto; // Auto: equal to the others
    int phase = 0;
    float green = 0;
    bool crossing = false;
    // The stop line, across the lanes that come in.
    Vec2 stop_left, stop_right;
};

struct Junction {
    std::uint32_t node = 0;  // id
    Vec2 centre;
    float z = 0;
    bool lifted = false;
    float radius = 0; // holds the arms' trims
    model::JunctionControl control = model::JunctionControl::None; // never Auto
    bool walk_signals = false;
    int phases = 0;
    std::vector<Arm> arms; // anticlockwise

    bool merges = false; // a single lane runs into a lane that others come along

    std::size_t roads() const { // that meet here; single lanes only hang on them
        return static_cast<std::size_t>(std::count_if(arms.begin(), arms.end(), [](const Arm& a) { return !a.single; }));
    }
    bool real() const { return roads() >= 3; }
    bool ruled() const { return real() || merges; }         // someone has to give way
    bool joins() const { return real() || roads() < arms.size(); } // lanes part or meet
};

struct LaneRun {
    std::uint32_t segment = 0; // id; 0: a way through a junction
    std::uint32_t strip = 0;   // in the segment's lanes
    std::int8_t direction = 1;
    LaneKind kind = LaneKind::Car;
    std::uint8_t turn = 0;     // LaneTurn of a way through a junction
    float width = 0;           // world units
    float speed = 50;          // km/h
    std::uint32_t from = kNone, to = kNone;                   // lanes a way through a junction joins
    std::uint32_t from_junction = kNone, to_junction = kNone; // of a segment's lane; both the same for a way through
    std::uint32_t arm_from = kNone, arm_to = kNone;           // arms at those junctions
    Line line;
    std::vector<Vec3> points; // the line on the ground
    std::vector<std::uint32_t> next;
    std::vector<std::uint32_t> conflicts; // ways through the same junction that cross or join this one
    // Neighbours in the same direction to change to, and the way to the lane one overtakes on (0: not here).
    std::uint32_t left = kNone, right = kNone;
    float pass = 0;
};

struct Walkway {
    enum class Kind : std::uint8_t { Pavement, Corner, Crossing } kind = Kind::Pavement;
    std::uint32_t a = 0, b = 0; // ends, numbered through the network
    std::uint32_t junction = kNone, arm = kNone;
    std::vector<Vec3> points;
    float length = 0;
};

struct Problem {
    std::uint32_t node = 0, segment = 0;
    std::string text;
};

// Roads that lie on each other at the same height but are not joined.
struct Loose {
    Vec2 at;
    std::uint32_t node = 0;                // a road's end that lies on another road, or 0: two roads cross
    std::uint32_t segment = 0, other = 0;  // `segment` belongs to the node
};

struct Layout {
    std::vector<SegmentShape> segments; // in the network's order
    std::vector<Junction> junctions;    // one for every node, in the network's order
    std::vector<LaneRun> lanes;
    std::vector<Walkway> walkways;
    std::vector<Vec3> walk_nodes;
    std::vector<std::uint32_t> walk_gates; // per junction: a walk node where people enter, or kNone
    std::vector<Problem> problems;
    std::vector<Loose> loose;
    std::unordered_map<std::uint32_t, std::uint32_t> segment_of, junction_of; // by id

    // The lane of a segment's strip, or kNone.
    std::uint32_t lane(std::uint32_t segment, std::uint32_t strip) const;
    const SegmentShape* shape(std::uint32_t segment) const;
    const Junction* junction(std::uint32_t node) const;
};

// The radius (m) of a junction's corners that nobody set: larger where the roads are faster.
inline float default_corner(float speed_kmh) { return std::clamp(3 + speed_kmh / 20, 3.5f, 10.0f); }

Curve curve_of(const model::RoadNetwork& roads, const model::RoadSegment& segment);
Layout lay_out(const model::RoadNetwork& roads, const Ground& ground);
// The height of a road at a place `s` along its segment.
float height_at(const SegmentShape& shape, float s, Vec2 at, const Ground& ground);

// What the signs and the segment say for one direction at a place along it (0 at node a, 1 at b).
float speed_at(const model::RoadSegment& segment, int direction, float t);
bool overtaking_at(const model::RoadSegment& segment, int direction, float t);
bool closed_to_traffic(const model::RoadSegment& segment, int direction);

} // namespace oe::roads
