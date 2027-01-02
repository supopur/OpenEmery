#pragma once
// Changing a road network: what the editor's tools do. Every function leaves a network that is whole
// (no segment without its nodes, no rule for a segment that is gone).

#include "oe/core/result.hpp"
#include "oe/roads/layout.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace oe::model {
struct Map;
}

namespace oe::roads {

using model::RoadNetwork;

struct RoadStyle {
    Lanes lanes;
    model::RoadSurface surface = model::RoadSurface::Asphalt;
    float speed = 50;
    model::Choice overtaking = model::Choice::Auto;

    static RoadStyle of(const Preset& preset, int hand);
    static RoadStyle of(const model::RoadSegment& segment);
    bool operator==(const RoadStyle&) const = default;
};

// Heights this far apart pass over each other, metres.
inline constexpr float kClearance = 4.5f;
inline constexpr float kShortest = 4 * kMetre;
inline constexpr float kMaxLift = 40; // metres
inline float flat_ground(float, float) { return 0; }

// --- Finding -----------------------------------------------------------------------------------

struct Place {
    std::uint32_t node = 0, segment = 0;
    float t = 0; // along the segment's curve
    Vec2 point;
    float distance = 1e30f;
};
// Without terrain, search in plan. A node picked explicitly can start a stroke on another level.
struct SnapLevel {
    Ground ground;
    float z = 0; // world height at the pointer
    std::uint32_t picked_node = 0;
    Vec2 pointer{}; // plan position of the pointer, for height above the ground

    bool accepts(const model::RoadNode& node) const;
    bool accepts(const RoadNetwork& roads, const model::RoadSegment& segment, float t, Vec2 at) const;
};
std::uint32_t node_near(const RoadNetwork& roads, Vec2 p, float reach, const SnapLevel& level = {});
std::optional<Place> segment_near(const RoadNetwork& roads, Vec2 p, float reach, const SnapLevel& level = {});
// The parameter of the curve nearest to a point.
float parameter_near(const Curve& curve, Vec2 p);
std::vector<std::uint32_t> segments_at(const RoadNetwork& roads, std::uint32_t node);
// Height above the ground at curve parameter t, metres. Without terrain, assume flat ground.
float lift_at(const RoadNetwork& roads, const model::RoadSegment& segment, float t,
              const Ground& ground = {});

struct SnapOptions {
    bool roads = true, angle = true, length = false, guides = true, grid = false;
    bool nodes = true; // goes on from where a road ends, also without `roads`
    float reach = 6 * kMetre; // of a node or a road's line; anywhere on a road counts as well
    float grid_size = 8 * kMetre;
};
struct Snap {
    enum class Kind : std::uint8_t { Free, Node, Segment, Angle, Guide, Grid } kind = Kind::Free;
    Vec2 point;
    std::uint32_t node = 0, segment = 0;
    float t = 0;
    // The line it holds to, to draw.
    std::optional<std::pair<Vec2, Vec2>> guide;
};
// `from`: where the stretch begins, for angles and lengths; `along`: the way it starts, if it is set.
Snap snap(const RoadNetwork& roads, Vec2 p, const SnapOptions& options, std::optional<Vec2> from = {},
          std::optional<Vec2> along = {}, const SnapLevel& level = {});

// --- Curves ------------------------------------------------------------------------------------

Curve straight(Vec2 a, Vec2 b);
Curve bend(Vec2 a, Vec2 corner, Vec2 b); // round one corner
Curve onwards(Vec2 a, Vec2 direction, Vec2 b); // leaves a along `direction`, an arc
// One stretch of a spline: leaves a along `out` and comes into b along `in`; a direction that is not given
// follows from the other as on an arc.
Curve spline(Vec2 a, Vec2 b, std::optional<Vec2> out, std::optional<Vec2> in = {});
// The direction of a spline at a point between two others.
Vec2 spline_direction(Vec2 before, Vec2 at, Vec2 after);
// The way out of a node that goes on where the only road there ends.
std::optional<Vec2> way_on(const RoadNetwork& roads, std::uint32_t node);

// --- Changing ----------------------------------------------------------------------------------

std::uint32_t next_id(const RoadNetwork& roads);
std::uint32_t add_node(RoadNetwork& roads, Vec2 p, float lift = 0);
std::uint32_t add_segment(RoadNetwork& roads, std::uint32_t a, std::uint32_t b, const Curve& curve,
                          const RoadStyle& style);
// A node in a segment: its id. `through`: only a node to bend it by, so signs hold on beyond it.
std::uint32_t split(RoadNetwork& roads, std::uint32_t segment, float t, bool through = false,
                    const Ground& ground = {});

struct Draw {
    Curve curve;
    Snap from, to;
    float lift_from = 0, lift_to = 0; // metres above the ground, for new nodes
    RoadStyle style;
    float reach = 5 * kMetre; // a crossing this near to a node goes through the node
    Ground ground = flat_ground;
    float deck_t = 0; // between two banks: curve parameter of a new node on a confirmed deck
};
// The same heights for the preview, grade check and crossings as for the finished road.
SegmentShape stroke_shape(const RoadNetwork& roads, const Draw& stroke);
// A visible surface near the given world height. Only follow a deck at the approach's level.
using SurfaceHeight = std::function<std::optional<float>(Vec3)>;
float deck_lift(Vec3 from, Vec2 at, const Ground& ground, const SurfaceHeight& surface);
void find_deck(const RoadNetwork& roads, Draw& stroke, const SurfaceHeight& surface);
struct Drawn {
    std::vector<std::uint32_t> segments;
    std::uint32_t first = 0, last = 0; // nodes
    int junctions = 0;                 // made on the way
};
// Lays a road and joins it with every road it crosses at the same height.
Result<Drawn> draw(RoadNetwork& roads, const Draw& stroke);
// Why a road cannot be laid like this, or an empty text.
std::string check(const RoadNetwork& roads, const Draw& stroke);

// A place on a lane of a road, for a single lane to begin or end at.
struct LanePlace {
    std::uint32_t segment = 0, strip = 0;
    std::uint32_t node = 0; // the road's end or a node in it; 0: it is cut there
    float t = 0;            // along the segment's curve
    Vec2 point, way;        // in the lane's middle; the way it is driven
};
// The lane at a place of a segment: `s` along its line, `side` to the right of it.
std::optional<LanePlace> lane_place(const RoadNetwork& roads, const Layout& layout, std::uint32_t segment, float s, float side);
struct LaneDraw {
    struct Point {
        Vec2 at;
        float lift = 0; // metres above the ground, for a new node
    };
    std::optional<LanePlace> from, to; // nothing: it begins or ends by itself
    std::vector<Point> points;         // with both ends
    RoadStyle style;                   // for a lane that begins and ends by itself
    Ground ground;                     // for splitting a road where the lane joins it
};
std::vector<Curve> lane_curves(const RoadNetwork& roads, const LaneDraw& lane);
std::string check(const RoadNetwork& roads, const LaneDraw& lane);
// One lane from lane to lane. It is driven the way those are, whichever end was drawn first.
Result<Drawn> draw(RoadNetwork& roads, const LaneDraw& lane);
// A stretch of a road of one lane that meets another road's lane at a low angle and runs its way: it hangs on that
// lane as a single lane does, where `draw(roads, stroke)` would cut the road open for a junction.
struct Slip {
    LaneDraw lane;
    Curve curve; // instead of the stroke's
};
// `from`, `to`: the lanes at the stroke's ends, if it begins or ends on a road. Nothing: draw it as any road.
std::optional<Slip> slip(const RoadNetwork& roads, const Draw& stroke, std::optional<LanePlace> from,
                         std::optional<LanePlace> to);
Result<Drawn> draw(RoadNetwork& roads, const Draw& stroke, const Slip& slip);
// Moves the ends of single lanes to the lanes they hang on, after a change of those.
void hold_lanes(RoadNetwork& roads);
// Whether a link is what a single lane hangs by at the node.
bool holds_a_lane(const RoadNetwork& roads, const model::RoadLink& link, std::uint32_t node);

// The segments that go on from this one to the next junctions or ends, with it.
std::vector<std::uint32_t> whole_road(const RoadNetwork& roads, std::uint32_t segment);
void remove_segment(RoadNetwork& roads, std::uint32_t segment); // and nodes that nothing uses any more
void remove_node(RoadNetwork& roads, std::uint32_t node);       // with its roads, or joins the two there
// Two segments at a node become one. Fails if they are not alike.
bool join(RoadNetwork& roads, std::uint32_t node, bool only_if_smooth = false);
// Puts one node onto another.
void merge_nodes(RoadNetwork& roads, std::uint32_t from, std::uint32_t into);
void move_node(RoadNetwork& roads, std::uint32_t node, Vec2 to);

std::vector<Loose> loose_places(const RoadNetwork& roads, const Ground& ground = flat_ground);
// The node that joins them.
std::uint32_t connect(RoadNetwork& roads, const Loose& place, const Ground& ground = {});

// The road goes through a node of two segments in one curve, or straight to it with a corner.
void smooth_node(RoadNetwork& roads, std::uint32_t node);
void corner_node(RoadNetwork& roads, std::uint32_t node);
// Turns one end of a segment so that it leaves the node along `out`.
void aim(RoadNetwork& roads, std::uint32_t segment, std::uint32_t node, Vec2 out);
void reverse_segment(RoadNetwork& roads, std::uint32_t segment);
// Another cross-section. Hand-made links of lanes that changed are dropped.
void set_lanes(RoadNetwork& roads, std::uint32_t segment, Lanes lanes);
void set_style(RoadNetwork& roads, std::uint32_t segment, const RoadStyle& style);
void set_left_hand(RoadNetwork& roads, bool on);
model::RoadApproach& approach(RoadNetwork& roads, std::uint32_t node, std::uint32_t segment);
// A ring in place of what is inside it; the roads that reach it are joined and give way.
// The least radius (world units) that holds the ring's own lanes. The roads that meet get tight corners.
float least_ring(const RoadStyle& style, int hand);
// The radius (world units) at which the roads that meet there have room to come in.
float roundabout_radius(const RoadNetwork& roads, Vec2 centre, const RoadStyle& style);
Result<Drawn> roundabout(RoadNetwork& roads, Vec2 centre, float radius, const RoadStyle& style);
// Drops what refers to nothing and rules that say nothing.
void tidy(RoadNetwork& roads);

// The map's own streets as roads without a surface (the floor's picture shows them already).
RoadNetwork from_streets(const model::Map& map, std::vector<std::uint32_t>* used = nullptr);

} // namespace oe::roads
