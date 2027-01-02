// Single lanes: roads of one lane whose ends hang on a lane of another road, not on its centre line.
#include "oe/roads/edit.hpp"

#include <algorithm>
#include <cmath>

namespace oe::roads {
namespace {

using model::RoadLink;
using model::RoadNetwork;
using model::RoadNode;
using model::RoadSegment;

struct End {
    Vec2 point, way; // of a lane at a node; the way it is driven
};

// Where a lane of a segment lies at its node a or b.
End end_of(const RoadNetwork& roads, const RoadSegment& s, std::uint32_t strip, bool at_a) {
    const Curve c = curve_of(roads, s);
    const Vec2 along = at_a ? c.tangent(0) : c.tangent(1);
    const float side = Section::of(s.lanes).middle(strip);
    return {(at_a ? c.p0 : c.p3) + right_of(along) * side, along * (s.lanes[strip].direction < 0 ? -1.0f : 1.0f)};
}

bool drives(const RoadSegment& s, std::uint32_t strip) {
    return strip < s.lanes.size() && is_driven(s.lanes[strip].kind) && s.lanes[strip].direction != 0;
}

struct Lane {
    std::uint32_t segment = 0, strip = 0;
};

// The road's lane that arrives at (or leaves) a node at a place.
std::optional<Lane> lane_at(const RoadNetwork& roads, std::uint32_t node, Vec2 p, bool arrives) {
    std::optional<Lane> best;
    float far = kMetre;
    for (const RoadSegment& s : roads.segments) {
        for (const bool at_a : {true, false}) {
            if ((at_a ? s.a : s.b) != node || (at_a ? s.end_a : s.end_b).on) {
                continue;
            }
            for (std::uint32_t i = 0; i < s.lanes.size(); ++i) {
                if (!drives(s, i) || ((s.lanes[i].direction > 0) != at_a) != arrives) {
                    continue;
                }
                if (const float d = distance(end_of(roads, s, i, at_a).point, p); d < far) {
                    far = d;
                    best = Lane{s.id, i};
                }
            }
        }
    }
    return best;
}

bool can(const RoadNetwork& roads, const std::optional<LanePlace>& place, bool arrives) {
    return !place || !place->node || lane_at(roads, place->node, place->point, arrives);
}

// +1: driven as it is drawn, -1: the other way, 0: neither fits.
int way_of(const RoadNetwork& roads, const LaneDraw& d) {
    const bool on = can(roads, d.from, true) && can(roads, d.to, false);
    const bool back = can(roads, d.from, false) && can(roads, d.to, true);
    if (!on || !back) {
        return on ? 1 : back ? -1 : 0;
    }
    // Both are possible: the way in which it bends less out of the one lane and into the other.
    const std::size_t n = d.points.size();
    float with = 0;
    if (d.from && n >= 2) {
        with += dot(d.from->way, unit(d.points[1].at - d.points[0].at));
    }
    if (d.to && n >= 2) {
        with += dot(d.to->way, unit(d.points[n - 1].at - d.points[n - 2].at));
    }
    return with < -0.01f ? -1 : 1;
}

} // namespace

std::optional<LanePlace> lane_place(const RoadNetwork& roads, const Layout& layout, std::uint32_t segment, float s, float side) {
    const SegmentShape* shape = layout.shape(segment);
    const RoadSegment* road = roads.segment(segment);
    if (!shape || !road || shape->line.empty()) {
        return {};
    }
    LanePlace out;
    out.segment = segment;
    float far = 1e30f;
    for (std::uint32_t i = 0; i < road->lanes.size(); ++i) {
        if (const float d = std::abs(shape->section.middle(i) - side); drives(*road, i) && d < far) {
            far = d;
            out.strip = i;
        }
    }
    if (far > 4 * kMetre) {
        return {};
    }
    const float whole = shape->line.length();
    for (const bool at_a : {true, false}) { // the end itself, unless it is cut back for a junction or a bend
        const Junction* j = layout.junction(at_a ? road->a : road->b);
        const Arm* arm = nullptr;
        for (const Arm& a : j->arms) {
            arm = a.segment == segment && a.at_a == at_a ? &a : arm;
        }
        const float off = at_a ? s : whole - s;
        if (!j->real() && arm && !arm->single && arm->trim < 1 && off < std::min(6 * kMetre, whole / 2)) {
            const End e = end_of(roads, *road, out.strip, at_a);
            out.node = j->node;
            out.t = at_a ? 0.0f : 1.0f;
            out.point = e.point;
            out.way = e.way;
            return out;
        }
    }
    const float low = shape->start + kShortest, high = shape->end - kShortest;
    s = low < high ? std::clamp(s, low, high) : (shape->start + shape->end) / 2;
    const Curve c = curve_of(roads, *road);
    out.t = parameter_near(c, shape->line.point(s));
    const Vec2 along = c.tangent(out.t);
    out.point = c.at(out.t) + right_of(along) * shape->section.middle(out.strip);
    out.way = along * (road->lanes[out.strip].direction < 0 ? -1.0f : 1.0f);
    return out;
}

std::vector<Curve> lane_curves(const RoadNetwork& roads, const LaneDraw& d) {
    std::vector<Curve> out;
    const std::size_t n = d.points.size();
    if (n < 2) {
        return out;
    }
    const float way = way_of(roads, d) < 0 ? -1.0f : 1.0f;
    std::vector<std::optional<Vec2>> along(n);
    if (d.from) {
        along.front() = d.from->way * way;
    }
    if (d.to) {
        along.back() = d.to->way * way;
    }
    for (std::size_t i = 1; i + 1 < n; ++i) {
        along[i] = spline_direction(d.points[i - 1].at, d.points[i].at, d.points[i + 1].at);
    }
    for (std::size_t i = 0; i + 1 < n; ++i) {
        out.push_back(spline(d.points[i].at, d.points[i + 1].at, along[i], along[i + 1]));
    }
    return out;
}

std::string check(const RoadNetwork& roads, const LaneDraw& d) {
    if (d.points.size() < 2) {
        return "Too short";
    }
    if (d.from && d.to && d.from->segment == d.to->segment && std::abs(d.from->t - d.to->t) < 0.01f) {
        return "Ends where it begins";
    }
    if (d.from && d.to && d.from->node && d.from->node == d.to->node) {
        return "Ends where it begins";
    }
    if (way_of(roads, d) == 0) {
        return "Lanes face each other";
    }
    for (const Curve& c : lane_curves(roads, d)) {
        const Line line = Line::of(c);
        if (line.length() < kShortest) {
            return "Too short";
        }
        for (float s = 2 * kMetre; s + 2 * kMetre < line.length(); s += 2 * kMetre) {
            const Vec2 a = line.direction(s - 2 * kMetre), b = line.direction(s + 2 * kMetre);
            if (std::abs(std::atan2(cross(a, b), dot(a, b))) > 1.6f) {
                return "Bends too tightly";
            }
        }
    }
    return {};
}

Result<Drawn> draw(RoadNetwork& roads, const LaneDraw& d) {
    if (std::string why = check(roads, d); !why.empty()) {
        return make_error(std::move(why));
    }
    const RoadNetwork before = roads;
    const int way = way_of(roads, d);
    const std::vector<Curve> curves = lane_curves(roads, d);
    // As the lane it comes from.
    model::RoadLane lane;
    RoadStyle style = d.style;
    if (const auto& like = d.from ? d.from : d.to) {
        const RoadSegment& s = *roads.segment(like->segment);
        lane.kind = s.lanes[like->strip].kind;
        lane.width = s.lanes[like->strip].width;
        style = RoadStyle::of(s);
        style.overtaking = model::Choice::Auto;
    } else if (!style.lanes.empty()) {
        lane.width = style.lanes.front().width;
    }
    lane.direction = static_cast<std::int8_t>(way);
    style.lanes = {lane};
    // The roads are cut where the lane begins and ends.
    const auto cut = [&](const LanePlace& p) {
        return p.node ? p.node : split(roads, p.segment, p.t, true, d.ground);
    };
    std::vector<std::uint32_t> nodes(d.points.size());
    if (d.from) {
        nodes.front() = cut(*d.from);
    }
    if (d.to) {
        LanePlace to = *d.to;
        if (d.from && !d.from->node && !to.node && to.segment == d.from->segment) { // it is in two now
            if (to.t > d.from->t) {
                to.t = (to.t - d.from->t) / (1 - d.from->t);
                to.segment = roads.segments.back().id;
            } else {
                to.t /= d.from->t;
            }
        }
        nodes.back() = cut(to);
    }
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (!nodes[i]) {
            nodes[i] = add_node(roads, d.points[i].at, d.points[i].lift);
        }
    }
    Drawn out;
    out.first = nodes.front();
    out.last = nodes.back();
    for (std::size_t i = 0; i < curves.size(); ++i) {
        out.segments.push_back(add_segment(roads, nodes[i], nodes[i + 1], curves[i], style));
    }
    const auto hang = [&](const LanePlace& place, std::uint32_t node, std::uint32_t segment, bool at_a) {
        const bool arrives = at_a == (way > 0); // the road's lane there: into the node, on into this one
        const auto lane_there = lane_at(roads, node, place.point, arrives);
        if (!lane_there) {
            return false;
        }
        RoadSegment& s = *roads.segment(segment);
        (at_a ? s.end_a : s.end_b) = model::RoadLaneEnd{true, place.point - roads.node(node)->position};
        roads.node(node)->links.push_back(arrives ? RoadLink{lane_there->segment, lane_there->strip, segment, 0}
                                                  : RoadLink{segment, 0, lane_there->segment, lane_there->strip});
        return true;
    };
    if ((d.from && !hang(*d.from, out.first, out.segments.front(), true)) ||
        (d.to && !hang(*d.to, out.last, out.segments.back(), false))) {
        roads = before;
        return make_error("No lane there");
    }
    hold_lanes(roads);
    tidy(roads);
    return out;
}

std::optional<Slip> slip(const RoadNetwork& roads, const Draw& stroke, std::optional<LanePlace> from,
                         std::optional<LanePlace> to) {
    if (stroke.style.lanes.size() != 1 || !is_driven(stroke.style.lanes[0].kind) || !stroke.style.lanes[0].direction) {
        return {};
    }
    const float way = stroke.style.lanes[0].direction < 0 ? -1.0f : 1.0f;
    // How many roads run through a node, without the single lanes that hang there.
    const auto through = [&](std::uint32_t node) {
        int n = 0;
        for (const RoadSegment& s : roads.segments) {
            n += (s.a == node && !s.end_a.on) + (s.b == node && !s.end_b.on);
        }
        return n;
    };
    const auto keep = [&](std::optional<LanePlace>& place, const Snap& at, Vec2 along) {
        const RoadSegment* s = place ? roads.segment(place->segment) : nullptr;
        const bool there = s && (at.segment ? at.segment == s->id : at.node && (s->a == at.node || s->b == at.node));
        // Not at a junction, and not where a road ends: there it goes on.
        if (!there || (at.node && through(at.node) != 2) || (place->node && through(place->node) != 2) ||
            dot(place->way, along * way) < 0.8f) {
            place.reset();
        }
    };
    keep(from, stroke.from, stroke.curve.tangent(0));
    keep(to, stroke.to, stroke.curve.tangent(1));
    if (!from && !to) {
        return {};
    }
    // Both ends on one piece of road: cutting it for the one would move the other.
    const std::uint32_t first = from ? from->segment : stroke.from.segment;
    if (first && first == (to ? to->segment : stroke.to.segment)) {
        return {};
    }
    RoadNetwork trial = roads;
    if (const auto made = draw(trial, stroke); made && made->junctions > 0) {
        return {}; // it crosses roads on its way, which a single lane does not join
    }
    Slip out;
    out.lane.style = stroke.style;
    out.lane.ground = stroke.ground;
    out.lane.from = from;
    out.lane.to = to;
    const Vec2 a = from ? from->point : stroke.curve.p0, b = to ? to->point : stroke.curve.p3;
    out.lane.points = {{a, stroke.lift_from}, {b, stroke.lift_to}};
    if (way_of(roads, out.lane) != static_cast<int>(way)) {
        return {};
    }
    out.curve = spline(a, b, from ? from->way * way : stroke.curve.tangent(0),
                       to ? std::optional(to->way * way) : std::nullopt);
    if (!from) {
        out.curve.p1 = a + (stroke.curve.p1 - stroke.curve.p0); // as its handle was set
    }
    return out;
}

Result<Drawn> draw(RoadNetwork& roads, const Draw& stroke, const Slip& slip) {
    RoadNetwork before = roads;
    // What the end that hangs on no lane meets.
    const auto meet = [&](const Snap& at) -> std::uint32_t {
        return at.node ? at.node : at.segment ? split(roads, at.segment, at.t, false, stroke.ground) : 0;
    };
    const std::uint32_t first = slip.lane.from ? 0 : meet(stroke.from), last = slip.lane.to ? 0 : meet(stroke.to);
    auto made = draw(roads, slip.lane);
    if (!made) {
        roads = std::move(before);
        return made;
    }
    RoadSegment& s = *roads.segment(made->segments.front());
    s.lanes = stroke.style.lanes;
    s.surface = stroke.style.surface;
    s.speed = stroke.style.speed;
    s.overtaking = stroke.style.overtaking;
    s.handle_a = slip.curve.p1 - slip.curve.p0;
    s.handle_b = slip.curve.p2 - slip.curve.p3;
    if (first) {
        merge_nodes(roads, made->first, first);
        made->first = first;
    }
    if (last) {
        merge_nodes(roads, made->last, last);
        made->last = last;
    }
    hold_lanes(roads);
    return made;
}

void hold_lanes(RoadNetwork& roads) {
    for (RoadSegment& s : roads.segments) {
        for (const bool at_a : {true, false}) {
            auto& end = at_a ? s.end_a : s.end_b;
            const RoadNode* n = end.on ? roads.node(at_a ? s.a : s.b) : nullptr;
            if (!n) {
                continue;
            }
            for (const RoadLink& l : n->links) {
                const bool out = l.to == s.id;
                if (!out && l.from != s.id) {
                    continue;
                }
                const RoadSegment* on = roads.segment(out ? l.from : l.to);
                const std::uint32_t strip = out ? l.from_lane : l.to_lane;
                if (!on || on == &s || !drives(*on, strip) || (on->a != n->id && on->b != n->id)) {
                    continue;
                }
                const bool there = on->a == n->id;
                if ((there ? on->end_a : on->end_b).on) {
                    continue;
                }
                const End e = end_of(roads, *on, strip, there);
                const Vec2 shift = e.point - n->position;
                // Away from the node: with the traffic that leaves it, against the traffic that arrives.
                const Vec2 way = out ? e.way : e.way * -1.0f;
                Vec2& handle = at_a ? s.handle_a : s.handle_b;
                if (distance(shift, end.shift) > 0.01f) {
                    end.shift = shift;
                }
                if (const float reach = length(handle); reach > 0.01f && distance(handle, way * reach) > 0.01f * reach) {
                    handle = way * reach;
                }
                break;
            }
        }
    }
}

bool holds_a_lane(const RoadNetwork& roads, const RoadLink& link, std::uint32_t node) {
    for (const std::uint32_t id : {link.from, link.to}) {
        const RoadSegment* s = roads.segment(id);
        if (s && ((s->a == node && s->end_a.on) || (s->b == node && s->end_b.on))) {
            return true;
        }
    }
    return false;
}

} // namespace oe::roads
