#include "oe/roads/edit.hpp"

#include "oe/model/map.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>
#include <unordered_map>

namespace oe::roads {
namespace {

using model::RoadNode;
using model::RoadSegment;

constexpr float kPi = std::numbers::pi_v<float>;

struct Box {
    Vec2 min{1e30f, 1e30f}, max{-1e30f, -1e30f};
    void add(Vec2 p) {
        min = {std::min(min.x, p.x), std::min(min.y, p.y)};
        max = {std::max(max.x, p.x), std::max(max.y, p.y)};
    }
    static Box of(const Curve& c) { // the handles hold the curve
        Box b;
        for (const Vec2 p : {c.p0, c.p1, c.p2, c.p3}) {
            b.add(p);
        }
        return b;
    }
    bool meets(const Box& o, float margin = 0) const {
        return min.x <= o.max.x + margin && o.min.x <= max.x + margin && min.y <= o.max.y + margin &&
               o.min.y <= max.y + margin;
    }
    float distance(Vec2 p) const {
        return std::hypot(std::max({min.x - p.x, 0.0f, p.x - max.x}), std::max({min.y - p.y, 0.0f, p.y - max.y}));
    }
};

float ease(float t) { return t * t * (3 - 2 * t); }

SegmentShape profile(const Curve& curve, const RoadNode& a, const RoadNode& b, const Ground& ground) {
    SegmentShape shape;
    shape.line = Line::of(curve);
    shape.lifted = a.lift > 0 || b.lift > 0;
    shape.z_a = ground(a.position.x, a.position.y) + a.lift * kMetre;
    shape.z_b = ground(b.position.x, b.position.y) + b.lift * kMetre;
    return shape;
}

bool same_curve(const RoadNetwork& roads, const RoadSegment& s, const Curve& c) {
    const Curve mine = curve_of(roads, s);
    return distance(mine.at(0.5f), c.at(0.5f)) < 2 * kMetre;
}

template <class Drop> void drop_links(RoadNetwork& roads, Drop&& drop) {
    for (RoadNode& n : roads.nodes) {
        std::erase_if(n.links, drop);
    }
}

} // namespace

RoadStyle RoadStyle::of(const Preset& p, int hand) {
    return {lanes_of(p, hand), p.surface, p.speed, model::Choice::Auto};
}
RoadStyle RoadStyle::of(const RoadSegment& s) { return {s.lanes, s.surface, s.speed, s.overtaking}; }

// --- Finding -----------------------------------------------------------------------------------

bool SnapLevel::accepts(const RoadNode& node) const {
    if (!ground || node.id == picked_node) return true;
    const float there = ground(node.position.x, node.position.y) + node.lift * kMetre;
    if (std::abs(there - z) < kClearance * kMetre) return true;
    // On a slope two ground roads can differ by more than the clearance in world
    // height while they still share a lift. Compare height above the ground.
    const float here = (z - ground(pointer.x, pointer.y)) / kMetre;
    return std::abs(node.lift - here) < kClearance;
}

bool SnapLevel::accepts(const RoadNetwork& roads, const RoadSegment& segment, float t, Vec2 at) const {
    if (!ground) return true;
    const float lift = lift_at(roads, segment, t, ground);
    const float there = ground(at.x, at.y) + lift * kMetre;
    if (std::abs(there - z) < kClearance * kMetre) return true;
    const float here = (z - ground(pointer.x, pointer.y)) / kMetre;
    return std::abs(lift - here) < kClearance;
}

std::uint32_t node_near(const RoadNetwork& roads, Vec2 p, float reach, const SnapLevel& level) {
    SnapLevel here = level;
    if (here.ground) here.pointer = p;
    std::uint32_t best = 0;
    for (const RoadNode& n : roads.nodes) {
        if (const float d = distance(p, n.position); d <= reach && here.accepts(n)) {
            reach = d;
            best = n.id;
        }
    }
    return best;
}

float parameter_near(const Curve& c, Vec2 p) {
    constexpr int kSteps = 48;
    float best = 0, far = 1e30f;
    for (int i = 0; i <= kSteps; ++i) {
        const float t = static_cast<float>(i) / kSteps;
        if (const float d = distance(c.at(t), p); d < far) {
            far = d;
            best = t;
        }
    }
    float step = 1.0f / kSteps;
    for (int i = 0; i < 14; ++i) {
        step /= 2;
        for (const float t : {std::max(0.0f, best - step), std::min(1.0f, best + step)}) {
            if (const float d = distance(c.at(t), p); d < far) {
                far = d;
                best = t;
            }
        }
    }
    return best;
}

std::optional<Place> segment_near(const RoadNetwork& roads, Vec2 p, float reach, const SnapLevel& level) {
    SnapLevel here = level;
    if (here.ground) here.pointer = p;
    std::optional<Place> best;
    for (const RoadSegment& s : roads.segments) {
        const Curve c = curve_of(roads, s);
        if (Box::of(c).distance(p) > reach) {
            continue;
        }
        const float t = parameter_near(c, p);
        const Vec2 at = c.at(t);
        if (const float d = distance(at, p); d <= reach && here.accepts(roads, s, t, at)) {
            reach = d;
            best = Place{0, s.id, t, at, d};
        }
    }
    return best;
}

std::vector<std::uint32_t> segments_at(const RoadNetwork& roads, std::uint32_t node) {
    std::vector<std::uint32_t> out;
    for (const RoadSegment& s : roads.segments) {
        if (s.a == node || s.b == node) {
            out.push_back(s.id);
        }
    }
    return out;
}

float lift_at(const RoadNetwork& roads, const RoadSegment& s, float t, const Ground& ground) {
    const RoadNode *a = roads.node(s.a), *b = roads.node(s.b);
    if (!a || !b || (a->lift == 0 && b->lift == 0)) return 0;
    t = std::clamp(t, 0.0f, 1.0f);
    if (!ground) return std::lerp(a->lift, b->lift, ease(t));
    const Curve curve = curve_of(roads, s);
    const SegmentShape shape = profile(curve, *a, *b, ground);
    const Vec2 p = curve.at(t);
    return (height_at(shape, shape.line.nearest(p).s, p, ground) - ground(p.x, p.y)) / kMetre;
}

namespace {

// The road whose surface is under a point; near its end, the end. A road that `from` lies on does not count:
// what leaves it at a low angle would never get away.
std::optional<Place> segment_over(const RoadNetwork& roads, Vec2 p, std::optional<Vec2> from, float& across,
                                  const SnapLevel& level) {
    std::optional<Place> best;
    for (const RoadSegment& s : roads.segments) {
        const Section section = Section::of(s.lanes);
        const float half = std::max(section.right(), -section.left());
        const Curve c = curve_of(roads, s);
        if (Box::of(c).distance(p) > half || (from && distance(c.at(parameter_near(c, *from)), *from) < 1)) {
            continue;
        }
        const float t = parameter_near(c, p);
        const Vec2 at = c.at(t);
        const float side = dot(p - at, right_of(c.tangent(t)));
        const float far = distance(at, p);
        if (far - std::abs(side) > 1 || side < section.left() || side > section.right() || (best && far >= best->distance)) {
            continue;
        }
        Place candidate{0, s.id, t, at, far};
        for (const std::uint32_t end : {s.a, s.b}) {
            const RoadNode* n = roads.node(end);
            if (n && distance(n->position, at) < half && level.accepts(*n)) {
                candidate.node = end;
                candidate.point = n->position;
            }
        }
        if (!candidate.node && !level.accepts(roads, s, t, at)) continue;
        across = half;
        best = candidate;
    }
    return best;
}

} // namespace

Snap snap(const RoadNetwork& roads, Vec2 p, const SnapOptions& o, std::optional<Vec2> from,
          std::optional<Vec2> along, const SnapLevel& level) {
    SnapLevel here = level;
    if (here.ground) here.pointer = p;
    Snap out;
    out.point = p;
    if (o.roads || o.nodes) {
        if (const std::uint32_t n = node_near(roads, p, o.reach, here)) {
            out.kind = Snap::Kind::Node;
            out.node = n;
            out.point = roads.node(n)->position;
            return out;
        }
        auto s = o.roads ? segment_near(roads, p, o.reach, here) : std::nullopt;
        float across = o.reach;
        if (!s) {
            s = segment_over(roads, p, from, across, here);
        }
        if (s && s->node) { // close to where that road ends
            out.kind = Snap::Kind::Node;
            out.node = s->node;
            out.point = s->point;
            return out;
        }
        if (s && o.roads) {
            out.kind = Snap::Kind::Segment;
            out.segment = s->segment;
            out.t = s->t;
            out.point = s->point;
            if (from) { // straight across, if that is near
                const RoadSegment& segment = *roads.segment(s->segment);
                const Curve c = curve_of(roads, segment);
                const float t = parameter_near(c, *from);
                const Vec2 at = c.at(t);
                if (t > 0.01f && t < 0.99f && distance(at, p) <= across &&
                    here.accepts(roads, segment, t, at)) {
                    out.t = t;
                    out.point = at;
                }
            }
            return out;
        }
    }
    if (o.guides) {
        // Lines that go on where a road ends, and square to it.
        float best = o.reach * 0.7f;
        for (const RoadSegment& s : roads.segments) {
            const Curve c = curve_of(roads, s);
            for (const bool at_a : {true, false}) {
                const Vec2 end = at_a ? c.p0 : c.p3;
                const Vec2 away = at_a ? c.tangent(0) * -1.0f : c.tangent(1);
                if (distance(p, end) > 200 * kMetre || (from && distance(*from, end) < 1)) {
                    continue;
                }
                for (const Vec2 d : {away, right_of(away), right_of(away) * -1.0f}) {
                    const float on = dot(p - end, d), off = std::abs(cross(d, p - end));
                    if (on > o.reach && off < best) {
                        best = off;
                        out.kind = Snap::Kind::Guide;
                        out.point = end + d * on;
                        out.guide = {{end, end + d * (on + 10 * kMetre)}};
                    }
                }
            }
        }
        // On a guide the angle may still count: where the two lines meet.
        if (out.kind == Snap::Kind::Guide && !(from && o.angle)) {
            return out;
        }
    }
    if (from && o.angle && distance(p, *from) > kMetre) {
        const Vec2 way = p - *from;
        float zero = 0;
        if (along) {
            zero = std::atan2(along->y, along->x);
        } else if (const auto s = segment_near(roads, *from, kMetre)) {
            const Vec2 t = curve_of(roads, *roads.segment(s->segment)).tangent(s->t);
            zero = std::atan2(t.y, t.x);
        }
        constexpr float kStep = kPi / 12;
        const float angle = std::atan2(way.y, way.x);
        const float held = zero + std::round((angle - zero) / kStep) * kStep;
        const Vec2 d{std::cos(held), std::sin(held)};
        if (std::abs(cross(d, way)) < o.reach) {
            Vec2 at = *from + d * dot(way, d);
            if (out.kind == Snap::Kind::Guide) {
                const auto [g0, g1] = *out.guide;
                float u = 0, v = 0;
                if (!meet(*from, d, g0, unit(g1 - g0), u, v) || distance(*from + d * u, p) > o.reach) {
                    return out;
                }
                at = *from + d * u;
            }
            out.kind = Snap::Kind::Angle;
            out.point = at;
        }
    }
    if (from && o.length && out.kind != Snap::Kind::Guide) {
        const Vec2 way = out.point - *from;
        const float l = length(way);
        if (l > 1) {
            out.point = *from + way * (std::max(o.grid_size, std::round(l / o.grid_size) * o.grid_size) / l);
        }
    }
    if (o.grid && out.kind == Snap::Kind::Free) {
        out.kind = Snap::Kind::Grid;
        out.point = {std::round(p.x / o.grid_size) * o.grid_size, std::round(p.y / o.grid_size) * o.grid_size};
    }
    return out;
}

// --- Curves ------------------------------------------------------------------------------------

Curve straight(Vec2 a, Vec2 b) { return {a, mix(a, b, 1.0f / 3), mix(a, b, 2.0f / 3), b}; }

Curve bend(Vec2 a, Vec2 corner, Vec2 b) {
    if (distance(a, corner) < 1 || distance(b, corner) < 1) {
        return straight(a, b);
    }
    return {a, mix(a, corner, 0.5523f), mix(b, corner, 0.5523f), b};
}

Curve onwards(Vec2 a, Vec2 direction, Vec2 b) {
    const Vec2 way = b - a, d = unit(direction);
    const float l = length(way);
    if (l < 1) {
        return straight(a, b);
    }
    const float angle = std::clamp(std::atan2(cross(d, way), dot(d, way)), -2.6f, 2.6f);
    if (std::abs(angle) < 0.01f) {
        return straight(a, b);
    }
    const float turned = 2 * angle, c = std::cos(turned), s = std::sin(turned);
    const Vec2 end{d.x * c - d.y * s, d.x * s + d.y * c};
    const float reach = std::abs(l * (4.0f / 3) * std::tan(turned / 4) / (2 * std::sin(turned / 2)));
    const float handle = std::min(reach, l * 1.2f);
    return {a, a + d * handle, b - end * handle, b};
}

namespace {

// So long that a turn by twice the angle between the chord and the end comes out as an arc.
float handle_length(Vec2 chord, Vec2 direction) {
    const float angle = std::abs(std::atan2(cross(direction, chord), dot(direction, chord)));
    const float half = std::cos(std::min(angle, 2.0f) / 2);
    return length(chord) * std::min(1 / (3 * half * half), 0.75f);
}

} // namespace

Curve spline(Vec2 a, Vec2 b, std::optional<Vec2> out, std::optional<Vec2> in) {
    const Vec2 chord = b - a;
    if (length(chord) < 1 || (!out && !in)) {
        return straight(a, b);
    }
    const Vec2 d = unit(chord);
    const auto mirrored = [&](Vec2 v) { return d * (2 * dot(v, d)) - v; };
    const Vec2 first = unit(out ? *out : mirrored(*in)), last = unit(in ? *in : mirrored(*out));
    return {a, a + first * handle_length(chord, first), b - last * handle_length(chord, last), b};
}

Vec2 spline_direction(Vec2 before, Vec2 at, Vec2 after) {
    const Vec2 in = at - before, on = after - at;
    const float a = std::max(length(in), 1.0f), b = std::max(length(on), 1.0f);
    const Vec2 sum = in * (b / a) + on * (a / b); // the nearer point counts more
    return length(sum) > 1e-3f ? unit(sum) : unit(on);
}

std::optional<Vec2> way_on(const RoadNetwork& roads, std::uint32_t node) {
    const auto at = segments_at(roads, node);
    if (at.size() != 1) {
        return std::nullopt;
    }
    const RoadSegment& s = *roads.segment(at[0]);
    const Curve c = curve_of(roads, s);
    return s.b == node ? c.tangent(1) : c.tangent(0) * -1.0f;
}

// --- Changing ----------------------------------------------------------------------------------

std::uint32_t next_id(const RoadNetwork& roads) {
    // From 101: the numbers name the junctions' lamps, and small ones are taken by lights set by hand.
    std::uint32_t top = 100;
    for (const RoadNode& n : roads.nodes) {
        top = std::max(top, n.id);
    }
    for (const RoadSegment& s : roads.segments) {
        top = std::max(top, s.id);
    }
    return top + 1;
}

std::uint32_t add_node(RoadNetwork& roads, Vec2 p, float lift) {
    RoadNode n;
    n.id = next_id(roads);
    n.position = p;
    n.lift = std::max(0.0f, lift);
    roads.nodes.push_back(n);
    return n.id;
}

std::uint32_t add_segment(RoadNetwork& roads, std::uint32_t a, std::uint32_t b, const Curve& c,
                          const RoadStyle& style) {
    RoadSegment s;
    s.id = next_id(roads);
    s.a = a;
    s.b = b;
    s.handle_a = c.p1 - c.p0;
    s.handle_b = c.p2 - c.p3;
    s.lanes = style.lanes;
    s.surface = style.surface;
    s.speed = style.speed;
    s.overtaking = style.overtaking;
    roads.segments.push_back(std::move(s));
    return roads.segments.back().id;
}

std::uint32_t split(RoadNetwork& roads, std::uint32_t id, float t, bool through, const Ground& ground) {
    const RoadSegment* old = roads.segment(id);
    if (!old) {
        return 0;
    }
    if (t <= 0.0001f || t >= 0.9999f) {
        return t < 0.5f ? old->a : old->b;
    }
    const auto [first, second] = curve_of(roads, *old).split(t);
    const std::uint32_t node = add_node(roads, first.p3, lift_at(roads, *old, t, ground));
    const std::uint32_t added = next_id(roads);
    RoadSegment& s = *roads.segment(id);
    RoadSegment tail = s;
    tail.id = added;
    tail.a = node;
    tail.end_a = {};
    tail.handle_a = second.p1 - second.p0;
    tail.handle_b = second.p2 - second.p3;
    tail.signs.clear();
    std::vector<model::RoadSign> head;
    if (through) { // what held at the cut goes on behind it
        for (const int way : {1, -1}) {
            auto& later = way > 0 ? tail.signs : head;
            const float at = way > 0 ? 0.0f : 1.0f;
            const auto dir = static_cast<std::int8_t>(way);
            if (const float speed = speed_at(s, way, t); speed != s.speed) {
                later.push_back({model::RoadSignKind::Speed, at, dir, speed});
            }
            RoadSegment plain = s;
            plain.signs.clear();
            if (overtaking_at(plain, way, t) && !overtaking_at(s, way, t)) {
                later.push_back({model::RoadSignKind::NoOvertaking, at, dir, 0});
            }
        }
    }
    for (model::RoadSign sign : s.signs) {
        if (sign.at < t) {
            sign.at /= t;
            head.push_back(sign);
        } else {
            sign.at = (sign.at - t) / (1 - t);
            tail.signs.push_back(sign);
        }
    }
    s.signs = std::move(head);
    const std::uint32_t far = s.b;
    s.b = node;
    s.end_b = {};
    s.handle_a = first.p1 - first.p0;
    s.handle_b = first.p2 - first.p3;
    roads.segments.push_back(std::move(tail));
    // The far junction knows the second half by its new number.
    if (RoadNode* n = roads.node(far)) {
        for (auto& a : n->approaches) {
            a.segment = a.segment == id ? added : a.segment;
        }
        for (auto& l : n->links) {
            l.from = l.from == id ? added : l.from;
            l.to = l.to == id ? added : l.to;
        }
    }
    return node;
}

SegmentShape stroke_shape(const RoadNetwork& roads, const Draw& stroke) {
    const auto end = [&](const Snap& s, Vec2 p, float lift) {
        RoadNode n;
        n.position = p;
        n.lift = lift;
        if (const RoadNode* node = s.node ? roads.node(s.node) : nullptr) {
            n.position = node->position;
            n.lift = node->lift;
        } else if (const RoadSegment* seg = s.segment ? roads.segment(s.segment) : nullptr) {
            n.lift = lift_at(roads, *seg, s.t, stroke.ground);
        }
        return n;
    };
    SegmentShape shape = profile(stroke.curve, end(stroke.from, stroke.curve.p0, stroke.lift_from),
                                 end(stroke.to, stroke.curve.p3, stroke.lift_to), stroke.ground);
    if (stroke.deck_t > 0) shape.lifted = true;
    return shape;
}

namespace {

// Trace only a nearly level deck. A high object by itself says nothing about which road we are on.
constexpr float kDeckTolerance = 0.5f * kMetre;

bool supported(Vec2 p, float z, const SurfaceHeight& surface) {
    const auto h = surface({p.x, p.y, z});
    return h && std::abs(*h - z) <= kDeckTolerance;
}

// At least a lane wide, not the top of a wall or a rail.
bool lane_wide(Vec2 p, Vec2 way, float z, const SurfaceHeight& surface) {
    const Vec2 across = right_of(way) * (1.5f * kMetre);
    return supported(p - across, z, surface) && supported(p + across, z, surface);
}

} // namespace

float deck_lift(Vec3 from, Vec2 at, const Ground& ground, const SurfaceHeight& surface) {
    const float below = ground(at.x, at.y);
    if (from.z - below < kClearance * kMetre || distance(flat(from), at) < kShortest) return 0;
    const auto z = surface({at.x, at.y, from.z});
    if (!z || !(std::abs(*z - from.z) <= kDeckTolerance && *z - below >= kClearance * kMetre)) return 0;
    const float lift = (*z - below) / kMetre;
    if (lift > kMaxLift || !lane_wide(at, unit(at - flat(from)), *z, surface)) return 0;
    const Vec2 mid = mix(flat(from), at, 0.5f);
    if (from.z - ground(mid.x, mid.y) >= kClearance * kMetre && !supported(mid, from.z, surface)) return 0;
    return lift;
}

void find_deck(const RoadNetwork& roads, Draw& stroke, const SurfaceHeight& surface) {
    stroke.deck_t = 0;
    const SegmentShape shape = stroke_shape(roads, stroke);
    const Line& line = shape.line;
    if (shape.lifted || std::abs(shape.z_a - shape.z_b) > kDeckTolerance || line.length() < 2 * kShortest) {
        return;
    }
    // Both ends on the banks: one continuous drop, with a deck across it. Look at terrain first;
    // checking the meshes is expensive on a large map.
    float first = -1, last = -1;
    const float step = std::max(2 * kMetre, line.length() / 128);
    for (float s = step; s < line.length(); s += step) {
        const Vec2 p = line.point(s);
        const float gap = std::min(shape.z_a, shape.z_b) - stroke.ground(p.x, p.y);
        if (gap > kMaxLift * kMetre) return;
        if (gap < kClearance * kMetre) continue;
        if (first < 0) {
            first = s;
        } else if (s - last > 1.5f * step) {
            return;
        }
        last = s;
    }
    const float centre = (first + last) / 2;
    if (last - first < kShortest || centre < kShortest || line.length() - centre < kShortest) return;
    const float t = parameter_near(stroke.curve, line.point(centre));
    const Vec2 p = stroke.curve.at(t);
    const float z = std::lerp(shape.z_a, shape.z_b, ease(centre / line.length()));
    const float lift = (z - stroke.ground(p.x, p.y)) / kMetre;
    if (!(lift >= kClearance && lift <= kMaxLift) || distance(p, stroke.curve.p0) < kShortest ||
        distance(p, stroke.curve.p3) < kShortest) return;
    if (supported(p, z, surface) && supported(line.point(first), z, surface) &&
        supported(line.point(last), z, surface) && lane_wide(p, line.direction(centre), z, surface)) {
        stroke.deck_t = t;
    }
}

std::string check(const RoadNetwork& roads, const Draw& stroke) {
    const SegmentShape shape = stroke_shape(roads, stroke);
    const Line& line = shape.line;
    if (line.length() < kShortest) {
        return "Too short";
    }
    if (stroke.style.lanes.empty()) {
        return "No lanes";
    }
    if (stroke.from.node && stroke.from.node == stroke.to.node) {
        return "Ends where it begins";
    }
    // An eased ramp is half as steep again in its middle. A drop in the ground is not a rise in the road.
    const auto end_at = [&](const Snap& s, Vec2 fallback) {
        if (const RoadNode* n = s.node ? roads.node(s.node) : nullptr) return n->position;
        return s.segment ? s.point : fallback;
    };
    const Vec2 start = end_at(stroke.from, stroke.curve.p0), end = end_at(stroke.to, stroke.curve.p3);
    const float lift_a = (shape.z_a - stroke.ground(start.x, start.y)) / kMetre;
    const float lift_b = (shape.z_b - stroke.ground(end.x, end.y)) / kMetre;
    // A ramp changes its lift. A road that keeps the same lift may follow a hill.
    // A level deck changes lift while its world height stays put.
    if (std::abs(lift_a - lift_b) > 0.05f && std::abs(shape.z_a - shape.z_b) * 1.5f / line.length() > 0.2f) {
        return "Too steep";
    }
    const Section c = Section::of(stroke.style.lanes);
    const float half = std::max(c.right(), -c.left());
    for (float s = 2 * kMetre; s + 2 * kMetre < line.length(); s += 2 * kMetre) {
        const Vec2 a = line.direction(s - 2 * kMetre), b = line.direction(s + 2 * kMetre);
        if (std::abs(std::atan2(cross(a, b), dot(a, b))) * half > 4 * kMetre) {
            return "Bends too tightly";
        }
    }
    return {};
}

Result<Drawn> draw(RoadNetwork& roads, const Draw& stroke) {
    if (std::string why = check(roads, stroke); !why.empty()) {
        return make_error(std::move(why));
    }
    RoadNetwork before = roads;
    const auto end = [&](const Snap& s, Vec2 at, float lift) {
        if (s.node && roads.node(s.node)) {
            return s.node;
        }
        if (s.segment && roads.segment(s.segment)) {
            return split(roads, s.segment, s.t, false, stroke.ground);
        }
        return add_node(roads, at, lift);
    };
    Drawn out;
    out.first = end(stroke.from, stroke.curve.p0, stroke.lift_from);
    Snap to = stroke.to;
    if (to.segment && to.segment == stroke.from.segment) { // it was cut just now
        const Vec2 at = stroke.curve.p3;
        const float z = stroke.ground(at.x, at.y) + stroke.lift_to * kMetre;
        if (const auto found = segment_near(roads, at, 2 * kMetre, {stroke.ground, z, 0, at})) {
            to.segment = found->segment;
            to.t = found->t;
        }
    }
    out.last = end(to, stroke.curve.p3, stroke.lift_to);
    if (out.first == out.last) {
        roads = std::move(before);
        return make_error("Ends where it begins");
    }
    Curve curve = stroke.curve;
    const Vec2 from = roads.node(out.first)->position, last = roads.node(out.last)->position;
    curve.p1 = curve.p1 + (from - curve.p0);
    curve.p0 = from;
    curve.p2 = curve.p2 + (last - curve.p3);
    curve.p3 = last;
    // Where it meets the others, in order.
    const Ground& ground = stroke.ground;
    SegmentShape shape = profile(curve, *roads.node(out.first), *roads.node(out.last), ground);
    if (stroke.deck_t > 0) shape.lifted = true;
    const Line& line = shape.line;
    const Box box = Box::of(curve);
    struct Meeting {
        float s;
        Vec2 point;
        std::uint32_t node = 0;
        std::uint32_t segment = 0;
    };
    std::vector<Meeting> meetings;
    const float shortest = std::min(kShortest, stroke.reach);
    for (const RoadSegment& s : roads.segments) {
        const Curve other = curve_of(roads, s);
        if (!box.meets(Box::of(other), stroke.reach)) {
            continue;
        }
        const RoadNode *a = roads.node(s.a), *b = roads.node(s.b);
        if (!a || !b) continue;
        const SegmentShape theirs = profile(other, *a, *b, ground);
        for (const Crossing& x : crossings(line, theirs.line)) {
            const float own = height_at(shape, x.s, x.point, ground);
            if (std::abs(own - height_at(theirs, x.u, x.point, ground)) < kClearance * kMetre) {
                meetings.push_back({x.s, x.point, 0, s.id});
            }
        }
    }
    for (const RoadNode& n : roads.nodes) { // a road that ends beside it, and nodes it runs over
        const auto near = line.nearest(n.position);
        if (near.distance >= 1.5f * kMetre) continue;
        const float own = height_at(shape, near.s, n.position, ground);
        const float z = ground(n.position.x, n.position.y) + n.lift * kMetre;
        if (std::abs(own - z) < kClearance * kMetre) {
            meetings.push_back({near.s, n.position, n.id});
        }
    }
    std::sort(meetings.begin(), meetings.end(), [](const Meeting& a, const Meeting& b) { return a.s < b.s; });
    std::vector<std::pair<float, std::uint32_t>> stops{{0.0f, out.first}}; // curve parameter, node
    for (const Meeting& m : meetings) {
        if (m.s < shortest || m.s > line.length() - shortest) {
            continue;
        }
        const float z = height_at(shape, m.s, m.point, ground);
        const SnapLevel level{ground, z, 0, m.point};
        std::uint32_t node = m.node ? m.node : node_near(roads, m.point, stroke.reach, level);
        if (!node) {
            const RoadSegment* target = roads.segment(m.segment);
            if (!target) continue;
            const Curve other = curve_of(roads, *target);
            float t = parameter_near(other, m.point);
            if (distance(other.at(t), m.point) > kMetre) { // already split at an earlier crossing
                const auto there = segment_near(roads, m.point, kMetre, level);
                if (!there) continue;
                target = roads.segment(there->segment);
                t = there->t;
            }
            node = split(roads, target->id, t, false, ground);
        }
        if (node == out.first || node == out.last || stops.back().second == node) {
            continue;
        }
        const float t = parameter_near(curve, roads.node(node)->position);
        if (t > stops.back().first + 0.001f && t < 0.999f) {
            stops.emplace_back(t, node);
            ++out.junctions;
        }
    }
    stops.emplace_back(1.0f, out.last);
    // The banks themselves need no lift. Keep the deck in the ordinary editable network with one
    // point between them, independent of any road passing under it.
    if (stroke.deck_t > 0 && stroke.deck_t < 1) {
        const Vec2 p = curve.at(stroke.deck_t);
        const float z = height_at(shape, line.nearest(p).s, p, ground);
        const float lift = (z - ground(p.x, p.y)) / kMetre;
        const auto next = std::find_if(stops.begin(), stops.end(), [&](const auto& stop) {
            return stop.first >= stroke.deck_t;
        });
        if (lift >= kClearance && distance(p, curve.at(next->first)) >= shortest &&
            distance(p, curve.at((next - 1)->first)) >= shortest) {
            stops.emplace(next, stroke.deck_t, add_node(roads, p, lift));
        }
    }
    for (std::size_t i = 0; i + 1 < stops.size(); ++i) {
        const auto [t0, a] = stops[i];
        const auto [t1, b] = stops[i + 1];
        const Curve rest = curve.split(t0).second;
        Curve part = t1 < 1 ? rest.split((t1 - t0) / (1 - t0)).first : rest;
        const Vec2 pa = roads.node(a)->position, pb = roads.node(b)->position;
        part.p1 = part.p1 + (pa - part.p0);
        part.p2 = part.p2 + (pb - part.p3);
        part.p0 = pa;
        part.p3 = pb;
        // Along a road that is there already: that one changes.
        const auto twin = std::find_if(roads.segments.begin(), roads.segments.end(), [&](const RoadSegment& s) {
            return ((s.a == a && s.b == b) || (s.a == b && s.b == a)) && same_curve(roads, s, part);
        });
        if (twin != roads.segments.end()) {
            const std::uint32_t id = twin->id;
            if (twin->a == b) {
                reverse_segment(roads, id);
            }
            set_style(roads, id, stroke.style);
            out.segments.push_back(id);
            continue;
        }
        out.segments.push_back(add_segment(roads, a, b, part, stroke.style));
    }
    tidy(roads);
    return out;
}

std::vector<std::uint32_t> whole_road(const RoadNetwork& roads, std::uint32_t segment) {
    std::vector<std::uint32_t> out;
    if (!roads.segment(segment)) {
        return out;
    }
    out.push_back(segment);
    for (const bool first : {true, false}) {
        std::uint32_t at = segment, node = first ? roads.segment(segment)->a : roads.segment(segment)->b;
        for (;;) {
            auto meet = segments_at(roads, node);
            if (meet.size() > 2) { // a road goes on past the single lanes that hang on it
                std::erase_if(meet, [&](std::uint32_t id) {
                    const RoadSegment& s = *roads.segment(id);
                    return (s.a == node && s.end_a.on) || (s.b == node && s.end_b.on);
                });
            }
            if (meet.size() != 2 || meet[0] == meet[1] || (meet[0] != at && meet[1] != at)) {
                break;
            }
            at = meet[0] == at ? meet[1] : meet[0];
            if (std::find(out.begin(), out.end(), at) != out.end()) {
                break; // round in a ring
            }
            out.push_back(at);
            const RoadSegment& s = *roads.segment(at);
            node = s.a == node ? s.b : s.a;
        }
    }
    return out;
}

void remove_segment(RoadNetwork& roads, std::uint32_t id) {
    const RoadSegment* s = roads.segment(id);
    if (!s) {
        return;
    }
    const std::uint32_t ends[2]{s->a, s->b};
    std::erase_if(roads.segments, [&](const RoadSegment& x) { return x.id == id; });
    for (const std::uint32_t n : ends) {
        const auto left = segments_at(roads, n);
        if (left.empty()) {
            std::erase_if(roads.nodes, [&](const RoadNode& x) { return x.id == n; });
        } else if (left.size() == 2) {
            join(roads, n, true); // the junction it made is gone
        }
    }
    tidy(roads);
}

void remove_node(RoadNetwork& roads, std::uint32_t id) {
    if (join(roads, id)) {
        return;
    }
    for (const std::uint32_t s : segments_at(roads, id)) {
        remove_segment(roads, s);
    }
    std::erase_if(roads.nodes, [&](const RoadNode& n) { return n.id == id; });
    tidy(roads);
}

bool join(RoadNetwork& roads, std::uint32_t id, bool only_if_smooth) {
    const auto at = segments_at(roads, id);
    const RoadNode* n = roads.node(id);
    if (at.size() != 2 || at[0] == at[1] || !n || (only_if_smooth && n->gate.on)) {
        return false;
    }
    RoadSegment first = *roads.segment(at[0]), second = *roads.segment(at[1]);
    // Both as they run through the node: first into it, second out of it.
    const bool flip_first = first.b != id, flip_second = second.a != id;
    const auto flip = [](RoadSegment& s) {
        std::swap(s.a, s.b);
        std::swap(s.handle_a, s.handle_b);
        std::swap(s.end_a, s.end_b);
        reverse(s.lanes);
        for (auto& sign : s.signs) {
            sign.at = 1 - sign.at;
            sign.direction = static_cast<std::int8_t>(-sign.direction);
        }
    };
    if ((flip_first ? first.end_a : first.end_b).on || (flip_second ? second.end_b : second.end_a).on) {
        return false; // one hangs on the other
    }
    if (flip_first) {
        flip(first);
    }
    if (flip_second) {
        flip(second);
    }
    if (!(RoadStyle::of(first) == RoadStyle::of(second)) || first.a == second.b) {
        return false;
    }
    const Curve a = curve_of(roads, first), b = curve_of(roads, second);
    const float la = length(a.p3 - a.p2), lb = length(b.p1 - b.p0);
    if (la + lb < 0.01f) {
        return false;
    }
    const Line one = Line::of(a), two = Line::of(b);
    const float by_length = one.length() / std::max(1.0f, one.length() + two.length());
    float t = std::clamp(la / (la + lb), 0.05f, 0.95f);
    if (std::abs(t - by_length) > 0.3f) {
        t = by_length;
    }
    const Curve whole{a.p0, a.p0 + (a.p1 - a.p0) * (1 / t), b.p3 + (b.p2 - b.p3) * (1 / (1 - t)), b.p3};
    if (only_if_smooth) {
        const Line merged = Line::of(whole);
        for (const Line* part : {&one, &two}) {
            for (int i = 0; i <= 8; ++i) {
                if (merged.nearest(part->point(part->length() * static_cast<float>(i) / 8)).distance > 0.3f * kMetre) {
                    return false;
                }
            }
        }
    }
    RoadSegment made = first;
    made.b = second.b;
    made.end_b = second.end_b;
    made.handle_a = whole.p1 - whole.p0;
    made.handle_b = whole.p2 - whole.p3;
    for (auto& sign : made.signs) {
        sign.at *= t;
    }
    for (auto sign : second.signs) {
        sign.at = t + sign.at * (1 - t);
        made.signs.push_back(sign);
    }
    // The far ends know them by the number that stays; lanes keep their places unless it was turned.
    const auto rename = [&](std::uint32_t node, std::uint32_t old, bool flipped) {
        RoadNode* far = roads.node(node);
        if (!far) {
            return;
        }
        for (auto& x : far->approaches) {
            x.segment = x.segment == old ? made.id : x.segment;
        }
        const auto lanes = static_cast<std::uint32_t>(made.lanes.size());
        for (auto& l : far->links) {
            if (l.from == old) {
                l.from = made.id;
                l.from_lane = flipped && l.from_lane < lanes ? lanes - 1 - l.from_lane : l.from_lane;
            }
            if (l.to == old) {
                l.to = made.id;
                l.to_lane = flipped && l.to_lane < lanes ? lanes - 1 - l.to_lane : l.to_lane;
            }
        }
    };
    const std::uint32_t gone = second.id;
    rename(made.a, made.id, flip_first);
    rename(made.b, gone, flip_second);
    std::erase_if(roads.segments, [&](const RoadSegment& s) { return s.id == gone; });
    *roads.segment(made.id) = std::move(made);
    std::erase_if(roads.nodes, [&](const RoadNode& x) { return x.id == id; });
    tidy(roads);
    return true;
}

void move_node(RoadNetwork& roads, std::uint32_t id, Vec2 to) {
    RoadNode* n = roads.node(id);
    if (!n) {
        return;
    }
    // Straight roads stay straight; bent ones keep their direction at the far end and grow with the distance.
    for (RoadSegment& s : roads.segments) {
        if (s.a != id && s.b != id) {
            continue;
        }
        const Curve c = curve_of(roads, s);
        const Vec2 a = s.a == id ? to + s.end_a.shift : c.p0, b = s.b == id ? to + s.end_b.shift : c.p3;
        const float before = distance(c.p0, c.p3), after = distance(a, b);
        const Vec2 chord = unit(c.p3 - c.p0);
        const bool is_straight = std::abs(cross(chord, s.handle_a)) < 0.02f * before &&
                                 std::abs(cross(chord, s.handle_b)) < 0.02f * before;
        if (is_straight) {
            const Curve fresh = straight(a, b);
            s.handle_a = fresh.p1 - fresh.p0;
            s.handle_b = fresh.p2 - fresh.p3;
        } else if (before > 1 && after > 1) {
            const float by = after / before;
            const Vec2 way = unit(b - a);
            // The handle at the moved end turns with the chord.
            const float turn = std::atan2(cross(chord, way), dot(chord, way)), co = std::cos(turn), si = std::sin(turn);
            const auto turned = [&](Vec2 h) { return Vec2{h.x * co - h.y * si, h.x * si + h.y * co} * by; };
            s.handle_a = s.a == id ? turned(s.handle_a) : s.handle_a * by;
            s.handle_b = s.b == id ? turned(s.handle_b) : s.handle_b * by;
        }
    }
    n->position = to;
}

void merge_nodes(RoadNetwork& roads, std::uint32_t from, std::uint32_t into) {
    const RoadNode* target = roads.node(into);
    if (from == into || !target || !roads.node(from)) {
        return;
    }
    move_node(roads, from, target->position);
    for (RoadSegment& s : roads.segments) {
        s.a = s.a == from ? into : s.a;
        s.b = s.b == from ? into : s.b;
    }
    std::erase_if(roads.segments, [](const RoadSegment& s) { return s.a == s.b; });
    std::erase_if(roads.nodes, [&](const RoadNode& n) { return n.id == from; });
    tidy(roads);
}

std::vector<Loose> loose_places(const RoadNetwork& roads, const Ground& ground) {
    std::vector<Loose> out;
    struct Shape {
        const RoadSegment* s;
        Curve curve;
        Box box;
        Section section;
        std::optional<SegmentShape> path;
    };
    std::vector<Shape> shapes;
    std::unordered_map<std::uint32_t, int> uses;
    for (const RoadSegment& s : roads.segments) {
        if (roads.node(s.a) && roads.node(s.b)) {
            const Curve c = curve_of(roads, s);
            shapes.push_back({&s, c, Box::of(c), Section::of(s.lanes), {}});
            ++uses[s.a], ++uses[s.b];
        }
    }
    const auto path = [&](Shape& s) -> const SegmentShape& {
        if (!s.path) {
            s.path = profile(s.curve, *roads.node(s.s->a), *roads.node(s.s->b), ground);
        }
        return *s.path;
    };
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        for (std::size_t k = 0; k < shapes.size(); ++k) {
            Shape &a = shapes[i], &b = shapes[k];
            const float half = std::max(b.section.right(), -b.section.left());
            if (i == k || !a.box.meets(b.box, half) || a.s->a == b.s->a || a.s->a == b.s->b || a.s->b == b.s->a ||
                a.s->b == b.s->b) {
                continue;
            }
            bool ends = false;
            for (const std::uint32_t id : {a.s->a, a.s->b}) {
                const RoadNode& n = *roads.node(id);
                if (uses[id] != 1 || b.box.distance(n.position) > half) {
                    continue;
                }
                const auto near = path(b).line.nearest(n.position);
                const float z = ground(n.position.x, n.position.y) + n.lift * kMetre;
                if (near.side >= b.section.left() && near.side <= b.section.right() &&
                    near.distance - std::abs(near.side) < 1 &&
                    std::abs(z - height_at(path(b), near.s, n.position, ground)) < kMetre) {
                    out.push_back({path(b).line.point(near.s), id, a.s->id, b.s->id});
                    ends = true;
                }
            }
            if (ends || k < i) {
                continue;
            }
            for (const Crossing& x : crossings(path(a).line, path(b).line)) {
                const float za = height_at(path(a), x.s, x.point, ground);
                const float zb = height_at(path(b), x.u, x.point, ground);
                const bool told = std::any_of(out.begin(), out.end(), [&](const Loose& l) {
                    return l.node && ((l.segment == b.s->id && l.other == a.s->id)) && distance(l.at, x.point) < 2 * half;
                });
                if (!told && std::abs(za - zb) < kClearance * kMetre) {
                    out.push_back({x.point, 0, a.s->id, b.s->id});
                }
            }
        }
    }
    // Two ends side by side.
    std::vector<std::pair<const RoadNode*, std::uint32_t>> ends;
    for (const Shape& s : shapes) {
        for (const std::uint32_t id : {s.s->a, s.s->b}) {
            if (uses[id] == 1) {
                ends.emplace_back(roads.node(id), s.s->id);
            }
        }
    }
    for (std::size_t i = 0; i < ends.size(); ++i) {
        for (std::size_t k = i + 1; k < ends.size(); ++k) {
            const auto &[a, sa] = ends[i];
            const auto &[b, sb] = ends[k];
            if (sa != sb && distance(a->position, b->position) < 2 * kMetre && std::abs(a->lift - b->lift) < 1 &&
                std::none_of(out.begin(), out.end(), [&](const Loose& l) { return l.node == a->id || l.node == b->id; })) {
                out.push_back({b->position, a->id, sa, sb});
            }
        }
    }
    // Two ends that lie on each other's roads are one place.
    for (std::size_t i = 0; i < out.size(); ++i) {
        for (std::size_t k = out.size(); k-- > i + 1;) {
            if (distance(out[i].at, out[k].at) < 4 * kMetre && out[i].segment == out[k].other && out[i].other == out[k].segment) {
                out.erase(out.begin() + static_cast<std::ptrdiff_t>(k));
            }
        }
    }
    return out;
}

std::uint32_t connect(RoadNetwork& roads, const Loose& place, const Ground& ground) {
    // Where a road is cut, or its end if that is as near as no matter.
    const auto cut = [&](std::uint32_t id) -> std::uint32_t {
        const RoadSegment* s = roads.segment(id);
        if (!s) {
            return 0;
        }
        for (const std::uint32_t end : {s->a, s->b}) {
            if (const RoadNode* n = roads.node(end); n && distance(n->position, place.at) < kShortest) {
                return end;
            }
        }
        return split(roads, id, parameter_near(curve_of(roads, *s), place.at), false, ground);
    };
    const std::uint32_t into = cut(place.other), from = place.node ? place.node : cut(place.segment);
    if (!into || !from) {
        return 0;
    }
    merge_nodes(roads, from, into);
    return into;
}

void aim(RoadNetwork& roads, std::uint32_t id, std::uint32_t node, Vec2 out) {
    RoadSegment* s = roads.segment(id);
    if (!s || (s->a != node && s->b != node) || length(out) < 1e-3f) {
        return;
    }
    const bool at_a = s->a == node;
    const RoadNode *here = roads.node(node), *there = roads.node(at_a ? s->b : s->a);
    if (!here || !there) {
        return;
    }
    if ((at_a ? s->end_a : s->end_b).on) { // it goes the way of its lane
        return;
    }
    const Curve now = curve_of(roads, *s);
    const Vec2 from = at_a ? now.p0 : now.p3, to = at_a ? now.p3 : now.p0, chord = to - from;
    Vec2 &mine = at_a ? s->handle_a : s->handle_b, &theirs = at_a ? s->handle_b : s->handle_a;
    // An end that nothing holds and nobody has bent follows as on an arc.
    const bool plain = std::abs(cross(unit(chord), theirs)) < 1;
    if (plain && segments_at(roads, there->id).size() == 1) {
        const Curve c = spline(from, to, out);
        mine = c.p1 - c.p0;
        theirs = c.p2 - c.p3;
        return;
    }
    mine = unit(out) * handle_length(chord, unit(out));
}

void smooth_node(RoadNetwork& roads, std::uint32_t node) {
    const auto at = segments_at(roads, node);
    const RoadNode* n = roads.node(node);
    const auto hangs = [&](std::uint32_t id) {
        const RoadSegment& s = *roads.segment(id);
        return (s.a == node ? s.end_a : s.end_b).on;
    };
    if (!n || at.size() != 2 || at[0] == at[1] || hangs(at[0]) || hangs(at[1])) {
        return;
    }
    const auto beyond = [&](std::uint32_t id) {
        const RoadSegment& s = *roads.segment(id);
        return roads.node(s.a == node ? s.b : s.a)->position;
    };
    const Vec2 way = spline_direction(beyond(at[0]), n->position, beyond(at[1]));
    aim(roads, at[0], node, way * -1.0f);
    aim(roads, at[1], node, way);
}

void corner_node(RoadNetwork& roads, std::uint32_t node) {
    for (const std::uint32_t id : segments_at(roads, node)) {
        RoadSegment& s = *roads.segment(id);
        const bool at_a = s.a == node;
        if ((at_a ? s.end_a : s.end_b).on) {
            continue;
        }
        const Curve c = curve_of(roads, s);
        const Vec2 chord = at_a ? c.p3 - c.p0 : c.p0 - c.p3;
        (at_a ? s.handle_a : s.handle_b) = chord * (1.0f / 3);
    }
}

void reverse_segment(RoadNetwork& roads, std::uint32_t id) {
    RoadSegment* s = roads.segment(id);
    if (!s) {
        return;
    }
    std::swap(s->a, s->b);
    std::swap(s->handle_a, s->handle_b);
    std::swap(s->end_a, s->end_b);
    // The road stays as it is, its ends change names.
    reverse(s->lanes);
    for (auto& sign : s->signs) {
        sign.at = 1 - sign.at;
        sign.direction = static_cast<std::int8_t>(-sign.direction);
    }
    const auto n = static_cast<std::uint32_t>(s->lanes.size());
    for (RoadNode& node : roads.nodes) {
        for (auto& l : node.links) {
            if (l.from == id && l.from_lane < n) {
                l.from_lane = n - 1 - l.from_lane;
            }
            if (l.to == id && l.to_lane < n) {
                l.to_lane = n - 1 - l.to_lane;
            }
        }
    }
}

void set_lanes(RoadNetwork& roads, std::uint32_t id, Lanes lanes) {
    RoadSegment* s = roads.segment(id);
    if (!s || lanes.empty()) {
        return;
    }
    std::vector<model::RoadLink> kept;
    const auto alike = [&](std::uint32_t i) {
        return lanes.size() == s->lanes.size() && i < lanes.size() && lanes[i].kind == s->lanes[i].kind &&
               lanes[i].direction == s->lanes[i].direction;
    };
    // A single lane stays with the lane that lies where its own did.
    const Section was = Section::of(s->lanes), is = Section::of(lanes);
    const auto nearest = [&](std::uint32_t i) {
        std::uint32_t best = i;
        float far = 1e30f;
        for (std::uint32_t k = 0; k < lanes.size() && i < s->lanes.size(); ++k) {
            const float d = std::abs(is.middle(k) - was.middle(i));
            if (is_driven(lanes[k].kind) && lanes[k].direction == s->lanes[i].direction && d < far) {
                far = d;
                best = k;
            }
        }
        return std::pair{best, far < 1e29f};
    };
    for (RoadNode& n : roads.nodes) {
        for (auto& l : n.links) {
            if ((l.from != id && l.to != id) || !holds_a_lane(roads, l, n.id)) {
                continue;
            }
            std::uint32_t& mine = l.from == id ? l.from_lane : l.to_lane;
            if (const auto [to, found] = nearest(mine); found) {
                mine = to;
                kept.push_back(l);
            }
        }
    }
    drop_links(roads, [&](const model::RoadLink& l) {
        if (std::find(kept.begin(), kept.end(), l) != kept.end()) {
            return false;
        }
        return (l.from == id && !alike(l.from_lane)) || (l.to == id && !alike(l.to_lane));
    });
    s->lanes = std::move(lanes);
}

void set_style(RoadNetwork& roads, std::uint32_t id, const RoadStyle& style) {
    set_lanes(roads, id, style.lanes);
    if (RoadSegment* s = roads.segment(id)) {
        s->surface = style.surface;
        s->speed = style.speed;
        s->overtaking = style.overtaking;
    }
}

void set_left_hand(RoadNetwork& roads, bool on) {
    if (roads.left_hand == on) {
        return;
    }
    roads.left_hand = on;
    for (RoadSegment& s : roads.segments) {
        mirror(s.lanes);
        const auto n = static_cast<std::uint32_t>(s.lanes.size());
        for (RoadNode& node : roads.nodes) {
            for (auto& link : node.links) {
                if (link.from == s.id && link.from_lane < n) {
                    link.from_lane = n - 1 - link.from_lane;
                }
                if (link.to == s.id && link.to_lane < n) {
                    link.to_lane = n - 1 - link.to_lane;
                }
            }
        }
    }
}

model::RoadApproach& approach(RoadNetwork& roads, std::uint32_t node, std::uint32_t segment) {
    auto& list = roads.node(node)->approaches;
    for (auto& a : list) {
        if (a.segment == segment) {
            return a;
        }
    }
    list.push_back({});
    list.back().segment = segment;
    return list.back();
}

namespace {

// The ring has the lanes of one direction, two at most, and no strips but those outside.
RoadStyle ring_of(const RoadStyle& style, int hand) {
    RoadStyle ring = style;
    if (!one_way(ring.lanes)) {
        const auto middle = ring.lanes.begin() + static_cast<std::ptrdiff_t>(divider(ring.lanes, hand));
        hand > 0 ? ring.lanes.erase(ring.lanes.begin(), middle) : ring.lanes.erase(middle, ring.lanes.end());
    }
    for (int extra = count(ring.lanes, LaneKind::Car, 0) - 2; extra > 0; --extra) {
        const auto car = [](const model::RoadLane& l) { return l.kind == LaneKind::Car; };
        if (hand > 0) {
            ring.lanes.erase(std::ranges::find_if(ring.lanes, car));
        } else {
            ring.lanes.erase(std::next(std::find_if(ring.lanes.rbegin(), ring.lanes.rend(), car)).base());
        }
    }
    return ring;
}

} // namespace

float least_ring(const RoadStyle& style, int hand) {
    const Section c = Section::of(ring_of(style, hand).lanes);
    return (c.right() - c.left()) / 2 + 3 * kMetre;
}

float roundabout_radius(const RoadNetwork& roads, Vec2 centre, const RoadStyle& style) {
    const Section ring = Section::of(ring_of(style, hand_of(roads.left_hand)).lanes);
    const float own = (ring.right() - ring.left()) / 2;
    float widest = own, speed = 30;
    if (const std::uint32_t n = node_near(roads, centre, 2 * kMetre)) {
        for (const std::uint32_t id : segments_at(roads, n)) {
            const Section c = Section::of(roads.segment(id)->lanes);
            speed = std::max(speed, roads.segment(id)->speed);
            widest = std::max({widest, c.kerb_right, -c.kerb_left});
        }
    } else { // on open ground there is nothing to make room for
        return own + 6 * kMetre;
    }
    // A quarter of the ring holds half of two roads with their rounded corners, and a way between.
    // The ring bends away from the corner, so it takes a few metres more than the corner itself.
    const float corner = default_corner(speed) * kMetre;
    return std::max(own + 6 * kMetre, 2 * (widest + corner + 3.5f * kMetre) / (kPi / 2));
}

Result<Drawn> roundabout(RoadNetwork& roads, Vec2 centre, float radius, const RoadStyle& road) {
    const RoadStyle style = ring_of(road, hand_of(roads.left_hand));
    const Section c = Section::of(style.lanes);
    if (radius < least_ring(road, hand_of(roads.left_hand)) - 0.1f) {
        return make_error("Too small for its lanes");
    }
    RoadStyle ring = style;
    const int hand = hand_of(roads.left_hand);
    set_one_way(ring.lanes, true, hand);
    set_strip(ring.lanes, LaneKind::Parking, false, hand);
    set_strip(ring.lanes, LaneKind::AngledParking, false, hand);
    // The island has no pavement: the strips on the inside go.
    const auto inside_left = hand > 0; // anticlockwise where traffic keeps right
    std::erase_if(ring.lanes, [](const model::RoadLane& l) { return l.kind == LaneKind::Median; });
    while (!ring.lanes.empty() && !is_driven((inside_left ? ring.lanes.front() : ring.lanes.back()).kind)) {
        ring.lanes.erase(inside_left ? ring.lanes.begin() : ring.lanes.end() - 1);
    }
    ring.speed = std::min(style.speed, 30.0f);
    ring.overtaking = model::Choice::Off;
    RoadNetwork before = roads;
    // A roundabout on a junction takes its place at the height it has.
    float lift = 0;
    if (const std::uint32_t n = node_near(roads, centre, radius)) {
        lift = roads.node(n)->lift;
    }
    Drawn out;
    std::vector<std::uint32_t> corners;
    const float k = 0.5522847f * radius;
    const auto at = [&](int i) {
        const float a = kPi / 4 + kPi / 2 * static_cast<float>(i) * static_cast<float>(hand);
        return Vec2{std::cos(a), std::sin(a)};
    };
    for (int i = 0; i < 4; ++i) {
        const Vec2 p = at(i), q = at(i + 1);
        const Vec2 tp = right_of(p) * -static_cast<float>(hand), tq = right_of(q) * -static_cast<float>(hand);
        Draw arc;
        arc.style = ring;
        arc.curve = {centre + p * radius, centre + p * radius + tp * k, centre + q * radius - tq * k, centre + q * radius};
        arc.lift_from = arc.lift_to = lift;
        arc.reach = std::min(arc.reach, 0.3f * radius); // else roads end up at the corners of a small ring
        const auto known = [&](Vec2 where, Snap& s) {
            s.point = where;
            for (const std::uint32_t n : corners) {
                if (roads.node(n) && distance(roads.node(n)->position, where) < kMetre) {
                    s.node = n;
                }
            }
            if (!s.node) {
                if (const std::uint32_t n = node_near(roads, where, kMetre)) {
                    s.node = n;
                } else if (const auto seg = segment_near(roads, where, kMetre)) {
                    s.segment = seg->segment;
                    s.t = seg->t;
                }
            }
        };
        known(arc.curve.p0, arc.from);
        known(arc.curve.p3, arc.to);
        auto drawn = draw(roads, arc);
        if (!drawn) {
            roads = std::move(before);
            return drawn.error();
        }
        corners.push_back(drawn->first);
        corners.push_back(drawn->last);
        out.segments.insert(out.segments.end(), drawn->segments.begin(), drawn->segments.end());
        out.junctions += drawn->junctions;
    }
    // What is inside goes.
    std::vector<std::uint32_t> inside;
    const std::set<std::uint32_t> made(out.segments.begin(), out.segments.end());
    std::set<std::uint32_t> on_ring_nodes;
    for (const std::uint32_t id : made) {
        on_ring_nodes.insert({roads.segment(id)->a, roads.segment(id)->b});
    }
    const float outside = radius + (c.right() - c.left()) / 2 + 4.5f * kMetre;
    // An end inside the ring, on it, or loose and hidden under its outer half.
    const auto within = [&](std::uint32_t n) {
        const float from = distance(roads.node(n)->position, centre);
        return from < radius + kMetre || on_ring_nodes.contains(n) ||
               (from < outside && segments_at(roads, n).size() == 1);
    };
    for (const RoadSegment& s : roads.segments) {
        if (made.contains(s.id)) {
            continue;
        }
        const Curve curve = curve_of(roads, s);
        const bool stub = segments_at(roads, s.a).size() == 1 || segments_at(roads, s.b).size() == 1;
        const bool all = distance(curve.at(0.5f), centre) < (stub ? outside : radius * 0.98f) && within(s.a) && within(s.b);
        const float own = lift_at(roads, s, 0.5f);
        if (all && std::abs(own - lift) < kClearance) {
            inside.push_back(s.id);
        }
    }
    for (const std::uint32_t id : inside) {
        std::uint32_t ends[2]{roads.segment(id)->a, roads.segment(id)->b};
        std::erase_if(roads.segments, [&](const RoadSegment& s) { return s.id == id; });
        for (const std::uint32_t n : ends) {
            if (segments_at(roads, n).empty()) {
                std::erase_if(roads.nodes, [&](const RoadNode& x) { return x.id == n; });
            }
        }
    }
    // The corners of the ring that no road joins are not needed, where one curve can run on.
    std::set<std::uint32_t> ring_nodes;
    for (const std::uint32_t id : made) {
        ring_nodes.insert({roads.segment(id)->a, roads.segment(id)->b});
    }
    for (const std::uint32_t n : ring_nodes) {
        const auto meet = segments_at(roads, n);
        float whole = 0;
        for (const std::uint32_t id : meet) {
            whole += Line::of(curve_of(roads, *roads.segment(id))).length();
        }
        if (meet.size() == 2 && made.contains(meet[0]) && made.contains(meet[1]) && whole < 1.75f * radius) {
            const std::uint32_t stays = meet[0];
            if (join(roads, n)) { // two arcs of a circle: the one arc through both
                RoadSegment& s = *roads.segment(stays);
                const Vec2 p = unit(roads.node(s.a)->position - centre), q = unit(roads.node(s.b)->position - centre);
                const float turn = std::atan2(cross(p, q), dot(p, q));
                const float handle = 4.0f / 3.0f * std::tan(turn / 4) * radius;
                s.handle_a = Vec2{-p.y, p.x} * handle;
                s.handle_b = Vec2{q.y, -q.x} * handle;
            }
        }
    }
    std::erase_if(out.segments, [&](std::uint32_t id) { return !roads.segment(id); });
    // Who is in the ring goes first.
    for (RoadNode& n : roads.nodes) {
        int on_ring = 0, others = 0;
        for (const RoadSegment& s : roads.segments) {
            if (s.a == n.id || s.b == n.id) {
                ++(made.contains(s.id) ? on_ring : others);
            }
        }
        if (on_ring == 0 || others == 0) {
            continue;
        }
        n.control = model::JunctionControl::Priority;
        n.approaches.clear();
        // On a small ring the usual corners would reach into the next road's.
        float widest = 0, speed = 30;
        for (const std::uint32_t id : segments_at(roads, n.id)) {
            const RoadSegment& s = *roads.segment(id);
            const Section own = Section::of(s.lanes);
            speed = std::max(speed, s.speed);
            if (!made.contains(id)) {
                widest = std::max({widest, own.kerb_right, -own.kerb_left});
            }
        }
        const float room = (radius * kPi / 4 - widest) / kMetre - 2;
        if (room < default_corner(speed)) {
            n.corner = std::max(room, 0.5f);
        }
        for (const RoadSegment& s : roads.segments) {
            if (s.a != n.id && s.b != n.id) {
                continue;
            }
            const bool ring_arm = made.contains(s.id);
            model::RoadApproach a;
            a.segment = s.id;
            a.rule = ring_arm ? model::ApproachRule::Priority : model::ApproachRule::Yield;
            a.crossing = ring_arm ? model::Choice::Off : model::Choice::Auto;
            n.approaches.push_back(a);
        }
    }
    tidy(roads);
    return out;
}

void tidy(RoadNetwork& roads) {
    std::erase_if(roads.segments, [&](const RoadSegment& s) { return s.a == s.b || !roads.node(s.a) || !roads.node(s.b); });
    for (RoadNode& n : roads.nodes) {
        const auto here = [&](std::uint32_t id) {
            const RoadSegment* s = roads.segment(id);
            return s && (s->a == n.id || s->b == n.id);
        };
        std::erase_if(n.approaches, [&](const model::RoadApproach& a) {
            model::RoadApproach plain;
            plain.segment = a.segment;
            return !here(a.segment) || a == plain;
        });
        std::erase_if(n.links, [&](const model::RoadLink& l) {
            return !here(l.from) || l.from_lane >= roads.segment(l.from)->lanes.size() ||
                   (l.to && (!here(l.to) || l.to_lane >= roads.segment(l.to)->lanes.size()));
        });
    }
    // What a single lane hung on is gone: the node is its own again.
    for (RoadSegment& s : roads.segments) {
        for (const bool at_a : {true, false}) {
            auto& end = at_a ? s.end_a : s.end_b;
            const std::uint32_t id = at_a ? s.a : s.b;
            if (end.on && segments_at(roads, id).size() == 1) {
                RoadNode& n = *roads.node(id);
                n.position = n.position + end.shift;
                n.links.clear();
                end = {};
            }
        }
    }
}

// --- The original's streets ----------------------------------------------------------------------

RoadNetwork from_streets(const model::Map& map, std::vector<std::uint32_t>* used) {
    RoadNetwork roads;
    constexpr float kSame = 2 * kMetre;
    for (const auto& e : map.entities) {
        if (e.kind != model::MapEntityKind::Street || e.points.size() < 2) {
            continue;
        }
        std::vector<Vec2> points;
        for (const Vec3 p : e.points) {
            points.push_back(flat(p));
        }
        const Line line(points);
        if (line.length() < kShortest) {
            continue;
        }
        float half = 0;
        for (const float w : e.widths) {
            half = std::max(half, 2 * w); // stored: a quarter of the street
        }
        const float metres = std::clamp(2 * half / kMetre, 3.0f, 30.0f);
        const int each_way = metres > 11 ? std::min(3, static_cast<int>(metres / 2 / 3)) : 1;
        RoadStyle style;
        style.surface = model::RoadSurface::Hidden;
        for (int i = 0; i < 2 * each_way; ++i) {
            model::RoadLane l;
            l.width = metres / static_cast<float>(2 * each_way);
            l.direction = i < each_way ? -1 : 1;
            style.lanes.push_back(l);
        }
        // Pieces that one curve follows closely enough.
        std::uint32_t at = 0;
        const auto lay = [&](auto&& self, float s0, float s1, int depth) -> void {
            const Vec2 a = line.point(s0), b = line.point(s1);
            const float reach = (s1 - s0) / 3;
            const Curve c{a, a + line.direction(s0 + 1) * reach, b - line.direction(s1 - 1) * reach, b};
            const Line fitted = Line::of(c);
            float off = 0;
            for (int i = 1; i < 16; ++i) {
                off = std::max(off, fitted.nearest(line.point(s0 + (s1 - s0) * static_cast<float>(i) / 16)).distance);
            }
            if (off > 0.6f * kMetre && s1 - s0 > 3 * kShortest && depth < 7) {
                // Preferably at a corner of the line near the middle.
                float cut = (s0 + s1) / 2, far = (s1 - s0) * 0.3f;
                for (std::size_t i = 0; i < line.points().size(); ++i) {
                    if (const float d = std::abs(line.at(i) - (s0 + s1) / 2); d < far) {
                        far = d;
                        cut = line.at(i);
                    }
                }
                self(self, s0, cut, depth + 1);
                self(self, cut, s1, depth + 1);
                return;
            }
            Draw stroke;
            stroke.style = style;
            stroke.curve = c;
            const auto place = [&](Vec2 p, Snap& s) {
                s.point = p;
                s.node = node_near(roads, p, kSame);
                if (!s.node) {
                    if (const auto on = segment_near(roads, p, kSame)) {
                        s.segment = on->segment;
                        s.t = on->t;
                    }
                }
            };
            place(a, stroke.from);
            if (at && roads.node(at)) {
                stroke.from.node = at;
                stroke.from.segment = 0;
            }
            place(b, stroke.to);
            if (stroke.to.node == stroke.from.node) {
                stroke.to.node = 0;
            }
            if (auto drawn = draw(roads, stroke)) {
                at = drawn->last;
            } else if (length(b - a) >= kShortest) { // tight, but it was there: as it is
                const std::uint32_t n0 = stroke.from.node ? stroke.from.node : add_node(roads, a);
                const std::uint32_t n1 = stroke.to.node ? stroke.to.node : add_node(roads, b);
                add_segment(roads, n0, n1, c, style);
                at = n1;
            }
        };
        lay(lay, 0, line.length(), 0);
        if (used) {
            used->push_back(e.id);
        }
    }
    tidy(roads);
    return roads;
}

} // namespace oe::roads
