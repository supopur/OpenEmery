#pragma once
// RoadNetwork: roads as a mapper draws them (docs/editor.md "Roads", D-173). Native maps only.
//
// Nodes joined by curved segments. A segment is a cross-section of lanes; a node where three or more
// segments meet is a junction. This is the only thing that is stored: surfaces, markings, the paths of
// the traffic, stop lines and signals are made from it by oe::roads, in the editor for the picture and
// when the game loads the map. Never edit those: edit this.
//
// Positions are world units; widths, radii and heights above the ground are metres; speeds are km/h.

#include "oe/core/math.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace oe::model {

inline constexpr float kRoadUnitsPerMetre = 50;
// True to the size of the roads. Not the scale of the prototypes' speeds, where "81 km/h" is 500 units a second.
inline constexpr float kRoadUnitsPerKmh = kRoadUnitsPerMetre / 3.6f;

// The strips of a cross-section, from the left kerb to the right one seen from node a to node b.
enum class LaneKind : std::uint8_t {
    Car,
    Bus,       // buses and emergency vehicles
    Emergency, // emergency vehicles only
    Bike,
    Parking,       // along the kerb
    AngledParking, // across the kerb
    Shoulder,
    Median,
    Verge, // grass between the road and the pavement
    Sidewalk,
    Count
};

// The line between a strip and the next one on its right. Mixed lines are named from the left:
// SolidDashed has its solid line on the left, so those on the left may not cross it.
enum class LaneLine : std::uint8_t { Auto, None, Dashed, Solid, DoubleSolid, SolidDashed, DashedSolid, Count };

// Where a lane may go at the junction it runs into; 0: the junction decides.
enum LaneTurn : std::uint8_t { kTurnLeft = 1, kTurnStraight = 2, kTurnRight = 4 };

struct RoadLane {
    LaneKind kind = LaneKind::Car;
    float width = 3.25f;        // metres
    std::int8_t direction = 0;  // 1: from a to b, -1: from b to a, 0: nobody drives along it
    std::uint8_t turns = 0;     // LaneTurn bits
    LaneLine line = LaneLine::Auto;

    bool operator==(const RoadLane&) const = default;
};

enum class RoadSurface : std::uint8_t { Asphalt, DarkAsphalt, Concrete, Cobble, Gravel, Dirt, Hidden, Count };
enum class Choice : std::uint8_t { Auto, On, Off, Count };

// Signs are rules, not objects: they hold from where they stand to the next junction, for one
// direction. The post with the picture on it is a map object like any other.
enum class RoadSignKind : std::uint8_t { Speed, SpeedEnd, NoOvertaking, OvertakingEnd, NoEntry, Count };
struct RoadSign {
    RoadSignKind kind = RoadSignKind::Speed;
    float at = 0.5f;            // 0 at node a, 1 at node b
    std::int8_t direction = 1;  // of the traffic it is for
    float value = 30;           // Speed: km/h

    bool operator==(const RoadSign&) const = default;
};

// An end that hangs on one lane of another road at the node, not on the node itself. The link between the two
// lanes says on which; oe::roads::hold_lanes keeps `shift` (from the node, world units) with it.
struct RoadLaneEnd {
    bool on = false;
    Vec2 shift;

    bool operator==(const RoadLaneEnd&) const = default;
};

struct RoadSegment {
    std::uint32_t id = 0;
    std::uint32_t a = 0, b = 0; // nodes
    Vec2 handle_a, handle_b;    // of the cubic curve, from its ends
    RoadLaneEnd end_a, end_b;
    std::vector<RoadLane> lanes;
    RoadSurface surface = RoadSurface::Asphalt;
    float speed = 50;
    Choice overtaking = Choice::Auto;
    std::string name;
    std::vector<RoadSign> signs;

    bool operator==(const RoadSegment&) const = default;
};

enum class JunctionControl : std::uint8_t {
    Auto,
    None,       // first come, first served
    RightHand,  // priority to the right (to the left where traffic keeps left)
    Priority,   // a main road
    AllWayStop,
    Signals,
    Count
};
enum class ApproachRule : std::uint8_t { Auto, Priority, Yield, Stop, Count };

// How one segment meets a junction.
struct RoadApproach {
    std::uint32_t segment = 0;
    ApproachRule rule = ApproachRule::Auto;
    Choice crossing = Choice::Auto; // for people on foot
    float green = 0;                // seconds; 0: the junction's own
    std::int8_t phase = -1;         // of the signals; -1: by itself

    bool operator==(const RoadApproach&) const = default;
};

// A way through a junction set by hand. Lanes are places in the segments' `lanes`. A lane with links
// goes only where they say; to segment 0: nowhere.
struct RoadLink {
    std::uint32_t from = 0, from_lane = 0, to = 0, to_lane = 0;

    bool operator==(const RoadLink&) const = default;
};

struct RoadSpawn {
    std::string prototype;
    float weight = 1;

    bool operator==(const RoadSpawn&) const = default;
};

// Traffic that enters and leaves the map at a node.
struct RoadGate {
    bool on = false;
    float interval = 20; // seconds between two vehicles
    float limit = 8;     // of its own on the map at once
    std::vector<RoadSpawn> cars, buses, people;
    float people_interval = 20;

    bool operator==(const RoadGate&) const = default;
};

struct RoadNode {
    std::uint32_t id = 0;
    Vec2 position;
    float lift = 0;   // metres above the ground: a bridge or a ramp
    float corner = 0; // metres; 0: by the roads that meet
    JunctionControl control = JunctionControl::Auto;
    Choice walk_signals = Choice::Auto; // lights for people, where there are signals
    std::vector<RoadApproach> approaches;
    std::vector<RoadLink> links;
    RoadGate gate;

    bool operator==(const RoadNode&) const = default;
};

struct RoadNetwork {
    bool left_hand = false; // traffic keeps left
    std::vector<RoadNode> nodes;
    std::vector<RoadSegment> segments;

    bool empty() const { return nodes.empty() && segments.empty(); }
    template <class T> static auto* find_in(T& list, std::uint32_t id) {
        const auto at = std::find_if(list.begin(), list.end(), [id](const auto& x) { return x.id == id; });
        return at == list.end() ? nullptr : &*at;
    }
    RoadNode* node(std::uint32_t id) { return find_in(nodes, id); }
    const RoadNode* node(std::uint32_t id) const { return find_in(nodes, id); }
    RoadSegment* segment(std::uint32_t id) { return find_in(segments, id); }
    const RoadSegment* segment(std::uint32_t id) const { return find_in(segments, id); }

    bool operator==(const RoadNetwork&) const = default;
};

// --- What the game gets (oe::roads::expand). Never saved. ------------------------------------------

// Rules of a street or a path that a road made, beside what the original's maps can say.
// Distances and speeds in world units.
struct MapRoadRules {
    static constexpr float kNoLane = 1e30f;
    // Street: its line is where the directions part.
    bool forward = true, backward = true; // ordinary traffic may drive so
    bool left_hand = false;
    bool divided = false;
    // From the line to the usual lane, to the right of whoever drives there.
    float forward_lane = 0, backward_lane = 0;
    // The same to the bus or emergency lane; kNoLane: there is none.
    float forward_priority = kNoLane, backward_priority = kNoLane;
    // The same to where it overtakes: the next lane of its direction or the oncoming one.
    float forward_pass = kNoLane, backward_pass = kNoLane;
    float limit = 0;                                 // 0: none
    // Path: for the leg from each point to the next.
    std::vector<float> limits;
    std::vector<float> passes; // sideways to the lane for overtaking, positive to the right; 0: not here

    bool operator==(const MapRoadRules&) const = default;
};

struct MapRoadArm {
    Vec3 stop;       // the middle of the stop line
    Vec2 inward;     // the way in
    float half_width = 0;
    ApproachRule rule = ApproachRule::Auto; // Auto: equal to the others
    std::int32_t group = -1;                // of the signals

    bool operator==(const MapRoadArm&) const = default;
};
struct MapRoadCrossing {
    Vec3 a, b; // on the pavements
    float half_width = 0;
    std::int32_t arm = -1;
    bool signals = false;

    bool operator==(const MapRoadCrossing&) const = default;
};
struct MapRoadJunction {
    std::uint32_t node = 0; // also the number in the names of its lamps (docs/sim.md "Traffic lights")
    Vec3 centre;
    float radius = 0;
    JunctionControl control = JunctionControl::None; // never Auto
    std::vector<float> green;                        // seconds, by phase
    std::vector<std::uint8_t> phases;                // by group
    std::vector<MapRoadArm> arms;
    std::vector<MapRoadCrossing> crossings;

    bool operator==(const MapRoadJunction&) const = default;
};

} // namespace oe::model
