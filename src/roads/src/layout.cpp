#include "oe/roads/layout.hpp"

#include "oe/roads/edit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>

namespace oe::roads {
namespace {

using model::ApproachRule;
using model::Choice;
using model::JunctionControl;
using model::RoadLane;
using model::RoadNetwork;
using model::RoadNode;
using model::RoadSegment;
using model::RoadSignKind;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kCrossingDepth = 4 * kMetre; // of a zebra crossing
constexpr float kStopGap = 1 * kMetre;       // before it, to the stop line
constexpr float kReach = 60 * kMetre;        // how far from a junction its arms can still overlap
constexpr float kMergeApart = 3 * kMetre;    // lanes nearer than this are driven one after another
constexpr float kConflict = 2.2f * kMetre;   // ways nearer than this cannot be driven at once

float wrap(float a) {
    a = std::remainder(a, 2 * kPi);
    return a;
}

const model::RoadApproach* approach_of(const RoadNode& node, std::uint32_t segment) {
    const auto at = std::find_if(node.approaches.begin(), node.approaches.end(),
                                 [&](const auto& a) { return a.segment == segment; });
    return at == node.approaches.end() ? nullptr : &*at;
}

// The arm's own line, from the junction outwards.
Line outwards(const SegmentShape& s, bool at_a) { return at_a ? s.line : s.line.reversed(); }

class Builder {
  public:
    Builder(const RoadNetwork& roads, const Ground& ground)
        : roads_(roads), ground_(ground), hand_(hand_of(roads.left_hand)) {}

    Layout build() {
        shapes();
        arms();
        for (Junction& j : out_.junctions) {
            trim(j);
        }
        fit();
        for (std::size_t i = 0; i < out_.junctions.size(); ++i) {
            control(out_.junctions[i], roads_.nodes[i]);
        }
        lanes();
        for (std::uint32_t i = 0; i < out_.junctions.size(); ++i) {
            connect(i);
        }
        walkways();
        problems();
        return std::move(out_);
    }

  private:
    void shapes() {
        for (std::uint32_t i = 0; i < roads_.nodes.size(); ++i) {
            const RoadNode& n = roads_.nodes[i];
            out_.junction_of.emplace(n.id, i);
            Junction j;
            j.node = n.id;
            j.centre = n.position;
            j.lifted = n.lift > 0;
            j.z = ground_(n.position.x, n.position.y) + std::max(0.0f, n.lift) * kMetre;
            out_.junctions.push_back(std::move(j));
        }
        for (std::uint32_t i = 0; i < roads_.segments.size(); ++i) {
            const RoadSegment& s = roads_.segments[i];
            SegmentShape shape;
            shape.id = s.id;
            shape.section = Section::of(s.lanes);
            const auto a = out_.junction_of.find(s.a), b = out_.junction_of.find(s.b);
            if (a != out_.junction_of.end() && b != out_.junction_of.end() && s.a != s.b) {
                shape.line = Line::of(curve_of(roads_, s));
                const Junction &ja = out_.junctions[a->second], &jb = out_.junctions[b->second];
                shape.lifted = ja.lifted || jb.lifted;
                shape.z_a = ja.z;
                shape.z_b = jb.z;
            }
            shape.end = shape.mark_end = shape.line.length();
            out_.segment_of.emplace(s.id, i);
            out_.segments.push_back(std::move(shape));
        }
    }

    void arms() {
        for (std::uint32_t i = 0; i < roads_.segments.size(); ++i) {
            const RoadSegment& s = roads_.segments[i];
            const SegmentShape& shape = out_.segments[i];
            if (shape.line.empty()) {
                continue;
            }
            for (const bool at_a : {true, false}) {
                Arm arm;
                arm.segment = s.id;
                arm.shape = i;
                arm.at_a = at_a;
                arm.single = (at_a ? s.end_a : s.end_b).on;
                const Line line = outwards(shape, at_a);
                // The way out a little from the junction: a curve may start with a short bend.
                const Vec2 out = line.point(std::min(6 * kMetre, line.length())) - line.point(0);
                arm.angle = std::atan2(out.y, out.x);
                const Section& c = shape.section;
                arm.kerb_left = at_a ? -c.kerb_left : c.kerb_right;
                arm.kerb_right = at_a ? c.kerb_right : -c.kerb_left;
                arm.outer_left = at_a ? -c.left() : c.right();
                arm.outer_right = at_a ? c.right() : -c.left();
                for (const RoadLane& l : s.lanes) {
                    if (is_driven(l.kind)) {
                        ++((l.direction > 0) == at_a ? arm.lanes_out : arm.lanes_in);
                    }
                }
                out_.junctions[out_.junction_of.at(at_a ? s.a : s.b)].arms.push_back(arm);
            }
        }
        for (Junction& j : out_.junctions) {
            std::sort(j.arms.begin(), j.arms.end(), [](const Arm& a, const Arm& b) {
                return a.angle != b.angle ? a.angle < b.angle : a.segment < b.segment;
            });
        }
    }

    float corner_radius(const Junction& j) const {
        const RoadNode& n = *roads_.node(j.node);
        if (n.corner > 0) {
            return std::clamp(n.corner, 0.5f, 60.0f) * kMetre;
        }
        float speed = 0;
        for (const Arm& a : j.arms) {
            speed = std::max(speed, roads_.segments[a.shape].speed);
        }
        return default_corner(speed) * kMetre;
    }

    // How far each arm is cut back, so that no two overlap and the corners have room for their curve.
    void trim(Junction& j) {
        std::vector<Arm*> arms;
        for (Arm& a : j.arms) {
            if (!a.single) {
                arms.push_back(&a);
            }
        }
        const std::size_t n = arms.size();
        if (n == 2) {
            Arm &a = *arms[0], &b = *arms[1];
            const float step = std::max(std::abs(a.kerb_left - b.kerb_right), std::abs(a.kerb_right - b.kerb_left));
            if (step > 0.1f * kMetre) { // a taper between roads of different width
                a.trim = b.trim = std::clamp(step * 2, 3 * kMetre, 20 * kMetre);
            }
        }
        if (n < 2) {
            return;
        }
        if (n == 2) { // one curve goes through: nothing to round, however much it bends on either side
            const Vec2 da = outwards(out_.segments[arms[0]->shape], arms[0]->at_a).direction(0);
            const Vec2 db = outwards(out_.segments[arms[1]->shape], arms[1]->at_a).direction(0);
            if (dot(da, db) < 0 && std::abs(cross(da, db)) < 0.009f) {
                return;
            }
        }
        const float radius = corner_radius(j);
        for (std::size_t i = 0; i < n; ++i) {
            Arm &a = *arms[i], &b = *arms[(i + 1) % n];
            float between = b.angle - a.angle;
            if (between <= 0) {
                between += 2 * kPi;
            }
            if (between >= kPi * 0.997f) {
                continue; // straight on, or the outside of a bend
            }
            const Line la = outwards(out_.segments[a.shape], a.at_a), lb = outwards(out_.segments[b.shape], b.at_a);
            const Line left = la.part(0, std::min(kReach, la.length()), -a.outer_left);
            const Line right = lb.part(0, std::min(kReach, lb.length()), b.outer_right);
            float sa = 0, sb = 0;
            for (const Crossing& x : crossings(left, right)) {
                sa = std::max(sa, la.nearest(x.point).s);
                sb = std::max(sb, lb.nearest(x.point).s);
            }
            if (sa == 0 && sb == 0) {
                const Vec2 da = la.direction(0), db = lb.direction(0);
                float ta = 0, tb = 0;
                if (meet(right_of(da) * -a.outer_left, da, right_of(db) * b.outer_right, db, ta, tb)) {
                    sa = std::clamp(ta, 0.0f, kReach);
                    sb = std::clamp(tb, 0.0f, kReach);
                }
            }
            // The kerbs' curve is wider than the pavement's behind it by the pavement's width.
            const float pavement = std::min(a.outer_left - a.kerb_left, b.outer_right - b.kerb_right);
            const float room = std::max(0.0f, radius - pavement) / std::tan(std::max(between, 0.5f) / 2);
            const float curve = n == 2 ? std::min(room, 6 * kMetre) : std::min(room, 25 * kMetre);
            a.trim = std::max(a.trim, sa + curve);
            b.trim = std::max(b.trim, sb + curve);
        }
        if (n >= 3) {
            for (Arm* arm : arms) {
                Arm& a = *arm;
                a.trim = std::max(a.trim, 1.5f * kMetre);
            }
        }
    }

    // Short segments: both ends get what there is.
    void fit() {
        const auto arm_at = [&](std::uint32_t node, std::uint32_t segment, bool at_a) -> Arm* {
            for (Arm& a : out_.junctions[out_.junction_of.at(node)].arms) {
                if (a.segment == segment && a.at_a == at_a) {
                    return &a;
                }
            }
            return nullptr;
        };
        for (std::uint32_t i = 0; i < roads_.segments.size(); ++i) {
            const RoadSegment& s = roads_.segments[i];
            SegmentShape& shape = out_.segments[i];
            if (shape.line.empty()) {
                continue;
            }
            Arm *a = arm_at(s.a, s.id, true), *b = arm_at(s.b, s.id, false);
            const float whole = shape.line.length(), room = whole * 0.9f;
            if (a->trim + b->trim > room) {
                const float by = room / (a->trim + b->trim);
                a->trim *= by;
                b->trim *= by;
                crowded_.push_back(s.id);
            }
            for (Arm* arm : {a, b}) {
                const std::uint32_t id = arm == a ? s.a : s.b;
                const Junction& j = out_.junctions[out_.junction_of.at(id)];
                const auto* rule = approach_of(*roads_.node(id), s.id);
                const Choice choice = rule ? rule->crossing : Choice::Auto;
                const bool paved = arm->outer_left - arm->kerb_left > 1 && arm->outer_right - arm->kerb_right > 1;
                arm->crossing = choice == Choice::On || (choice == Choice::Auto && j.real() && paved && !arm->single);
                const float left_over = whole - a->trim - b->trim;
                if (arm->crossing && left_over < 2.5f * (kCrossingDepth + 2 * kStopGap)) {
                    arm->crossing = false; // no room for it
                }
                arm->stop = arm->trim + (arm->crossing ? kCrossingDepth + 2 * kStopGap
                                         : j.real()    ? std::min(kStopGap, left_over * 0.2f)
                                                       : 0);
            }
            shape.start = a->trim;
            shape.end = whole - b->trim;
            shape.mark_start = a->stop;
            shape.mark_end = whole - b->stop;
        }
        for (std::size_t i = 0; i < out_.junctions.size(); ++i) {
            merge(out_.junctions[i], roads_.nodes[i]);
        }
        for (SegmentShape& shape : out_.segments) {
            shape.lane_start = shape.mark_start;
            shape.lane_end = shape.mark_end;
        }
        for (Junction& j : out_.junctions) {
            for (const Arm& a : j.arms) {
                SegmentShape& shape = out_.segments[a.shape];
                (a.at_a ? shape.lane_start : shape.lane_end) = a.at_a ? a.stop : shape.line.length() - a.stop;
            }
        }
        for (Junction& j : out_.junctions) {
            for (const Arm& a : j.arms) {
                j.radius = std::max(j.radius, a.stop);
            }
        }
    }

    // Where a single lane runs into a lane, both wait before the place where they come too near to each other.
    void merge(Junction& j, const RoadNode& node) {
        for (Arm& single : j.arms) {
            const SegmentShape& mine = out_.segments[single.shape];
            if (!single.single || single.lanes_in == 0) {
                continue;
            }
            const auto link = std::find_if(node.links.begin(), node.links.end(),
                                           [&](const model::RoadLink& l) { return l.from == single.segment; });
            if (link == node.links.end()) {
                continue;
            }
            const Line out = outwards(mine, single.at_a);
            for (Arm& main : j.arms) {
                if (main.single || main.segment == link->to || main.lanes_in == 0) {
                    continue;
                }
                const Line along = outwards(out_.segments[main.shape], main.at_a);
                if (dot(along.direction(0), out.direction(0)) < 0.7f) {
                    continue;
                }
                const float side = dot(out.point(0) - along.point(0), right_of(along.direction(0)));
                const float room = std::min({kReach * 0.95f, along.length() * 0.45f, out.length() * 0.45f});
                const Line lane = along.part(0, std::min(along.length(), room * 1.2f + kMetre), side);
                float s = 0;
                while (s < room && lane.nearest(out.point(s)).distance < kMergeApart) {
                    s += 0.5f * kMetre;
                }
                s = std::min(s, room);
                single.stop = std::max(single.stop, s);
                main.stop = std::max(main.stop, s);
                j.merges = true;
            }
        }
    }

    void control(Junction& j, const RoadNode& node) {
        const std::size_t n = j.arms.size();
        for (Arm& arm : j.arms) {
            const SegmentShape& shape = out_.segments[arm.shape];
            const RoadSegment& s = roads_.segments[arm.shape];
            const float at = arm.at_a ? arm.stop : shape.line.length() - arm.stop;
            float low = 1e30f, high = -1e30f;
            for (std::size_t i = 0; i < s.lanes.size(); ++i) {
                if (is_driven(s.lanes[i].kind) && (s.lanes[i].direction > 0) != arm.at_a) {
                    low = std::min(low, shape.section.edges[i]);
                    high = std::max(high, shape.section.edges[i + 1]);
                }
            }
            if (low < high) {
                arm.stop_left = shape.line.beside(at, low);
                arm.stop_right = shape.line.beside(at, high);
            }
        }
        if (!j.ruled()) {
            return;
        }
        // How important each arm is, and the pair that runs through.
        std::vector<float> weight(n);
        int incoming = 0, wide = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const Arm& a = j.arms[i];
            const RoadSegment& s = roads_.segments[a.shape];
            weight[i] = static_cast<float>(a.lanes_in + a.lanes_out) * 25 + s.speed;
            if (s.surface == model::RoadSurface::Gravel || s.surface == model::RoadSurface::Dirt) {
                weight[i] -= 40;
            }
            if (a.single) {
                weight[i] -= 1000; // what joins gives way
            }
            incoming += a.lanes_in;
            wide += a.lanes_in >= 2;
        }
        std::size_t main_a = 0, main_b = 1;
        float best = -1e30f;
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t k = i + 1; k < n; ++k) {
                const float straight = std::abs(wrap(j.arms[i].angle - j.arms[k].angle)) / kPi; // 1: opposite
                if (const float score = weight[i] + weight[k] + straight * 45; score > best) {
                    best = score;
                    main_a = i;
                    main_b = k;
                }
            }
        }
        j.control = node.control;
        if (j.control == JunctionControl::Auto) {
            float others = -1e30f;
            for (std::size_t i = 0; i < n; ++i) {
                if (i != main_a && i != main_b) {
                    others = std::max(others, weight[i]);
                }
            }
            const float main = std::min(weight[main_a], weight[main_b]);
            j.control = !j.real()                           ? JunctionControl::Priority
                        : incoming < 2                      ? JunctionControl::None
                        : wide >= 3 || (n > 3 && incoming >= 7) ? JunctionControl::Signals
                        : n > 3 && others >= main - 5       ? JunctionControl::RightHand
                                                            : JunctionControl::Priority;
        }
        for (std::size_t i = 0; i < n; ++i) {
            Arm& a = j.arms[i];
            switch (j.control) {
            case JunctionControl::Priority:
                a.rule = i == main_a || i == main_b ? ApproachRule::Priority : ApproachRule::Yield;
                break;
            case JunctionControl::AllWayStop:
                a.rule = ApproachRule::Stop;
                break;
            default:
                break;
            }
        }
        // Signals: arms that face each other are green together.
        if (j.control == JunctionControl::Signals) {
            std::vector<int> phase(n, -1);
            for (std::size_t i = 0; i < n; ++i) {
                if (j.arms[i].lanes_in == 0) {
                    phase[i] = 0;
                    continue;
                }
                if (phase[i] >= 0) {
                    continue;
                }
                std::size_t facing = n;
                float most = 0.78f; // 140 degrees
                for (std::size_t k = i + 1; k < n; ++k) {
                    const float straight = std::abs(wrap(j.arms[i].angle - j.arms[k].angle)) / kPi;
                    if (phase[k] < 0 && j.arms[k].lanes_in > 0 && straight > most) {
                        most = straight;
                        facing = k;
                    }
                }
                phase[i] = j.phases;
                if (facing < n) {
                    phase[facing] = j.phases;
                }
                ++j.phases;
            }
            for (std::size_t i = 0; i < n; ++i) {
                j.arms[i].phase = phase[i];
                j.arms[i].green = 15;
            }
        }
        for (Arm& a : j.arms) {
            const auto* own = approach_of(node, a.segment);
            if (!own) {
                continue;
            }
            if (own->rule != ApproachRule::Auto && j.control != JunctionControl::Signals) {
                a.rule = own->rule;
            }
            if (own->phase >= 0) {
                a.phase = std::min<int>(own->phase, 7);
            }
            if (own->green > 0) {
                a.green = std::clamp(own->green, 3.0f, 300.0f);
            }
        }
        if (j.control == JunctionControl::Signals) {
            // Phases without an arm are left out; the numbers close up.
            std::array<int, 16> used{};
            for (const Arm& a : j.arms) {
                if (a.lanes_in > 0) {
                    used[static_cast<std::size_t>(a.phase)] = 1;
                }
            }
            std::array<int, 16> renumbered{};
            j.phases = 0;
            for (std::size_t i = 0; i < used.size(); ++i) {
                renumbered[i] = std::max(0, j.phases - (used[i] ? 0 : 1));
                j.phases += used[i];
            }
            for (Arm& a : j.arms) {
                a.phase = renumbered[static_cast<std::size_t>(a.phase)];
            }
            j.walk_signals = node.walk_signals != Choice::Off;
        }
    }

    std::vector<Vec3> on_ground(const Line& line, const SegmentShape* shape, const Junction* junction) const {
        std::vector<Vec3> out;
        out.reserve(line.points().size());
        for (const Vec2 p : line.points()) {
            float z = 0;
            if (shape && shape->lifted) {
                z = height_at(*shape, shape->line.nearest(p).s, p, ground_);
            } else if (junction && junction->lifted) {
                z = junction->z;
            } else {
                z = ground_(p.x, p.y);
            }
            out.push_back({p.x, p.y, z});
        }
        return out;
    }

    void lanes() {
        for (std::uint32_t i = 0; i < roads_.segments.size(); ++i) {
            const RoadSegment& s = roads_.segments[i];
            const SegmentShape& shape = out_.segments[i];
            if (shape.line.empty()) {
                continue;
            }
            const std::uint32_t ja = out_.junction_of.at(s.a), jb = out_.junction_of.at(s.b);
            const auto arm_index = [&](std::uint32_t j, bool at_a) {
                const auto& arms = out_.junctions[j].arms;
                for (std::uint32_t k = 0; k < arms.size(); ++k) {
                    if (arms[k].segment == s.id && arms[k].at_a == at_a) {
                        return k;
                    }
                }
                return kNone;
            };
            const std::uint32_t arm_a = arm_index(ja, true), arm_b = arm_index(jb, false);
            const auto first = static_cast<std::uint32_t>(out_.lanes.size());
            for (std::uint32_t k = 0; k < s.lanes.size(); ++k) {
                const RoadLane& lane = s.lanes[k];
                if (!is_driven(lane.kind) || lane.direction == 0) {
                    continue;
                }
                LaneRun run;
                run.segment = s.id;
                run.strip = k;
                run.direction = lane.direction > 0 ? 1 : -1;
                run.kind = lane.kind;
                run.width = lane.width * kMetre;
                run.speed = speed_at(s, run.direction, 0.5f);
                const float at = shape.section.middle(k);
                if (run.direction > 0) {
                    run.line = shape.line.part(shape.start, shape.lane_end, at);
                    run.from_junction = ja, run.to_junction = jb;
                    run.arm_from = arm_a, run.arm_to = arm_b;
                } else {
                    run.line = shape.line.part(shape.lane_start, shape.end, at).reversed();
                    run.from_junction = jb, run.to_junction = ja;
                    run.arm_from = arm_b, run.arm_to = arm_a;
                }
                run.points = on_ground(run.line, &shape, nullptr);
                out_.lanes.push_back(std::move(run));
            }
            neighbours(s, shape, first);
        }
    }

    // Which lane lies beside which, and where one may overtake.
    void neighbours(const RoadSegment& s, const SegmentShape& shape, std::uint32_t first) {
        for (std::uint32_t i = first; i < out_.lanes.size(); ++i) {
            LaneRun& run = out_.lanes[i];
            for (std::uint32_t k = first; k < out_.lanes.size(); ++k) {
                const LaneRun& other = out_.lanes[k];
                const int apart = static_cast<int>(other.strip) - static_cast<int>(run.strip);
                if (std::abs(apart) != 1) {
                    continue;
                }
                const LaneLine line = s.lanes[std::min(run.strip, other.strip)].line;
                const bool may_cross = line == LaneLine::Auto || line == LaneLine::None || line == LaneLine::Dashed ||
                                       (line == LaneLine::DashedSolid && apart > 0) ||
                                       (line == LaneLine::SolidDashed && apart < 0);
                const float across = shape.section.middle(other.strip) - shape.section.middle(run.strip);
                const bool to_right = (apart > 0) == (run.direction > 0);
                if (!may_cross) {
                    continue;
                }
                if (other.direction == run.direction) {
                    (to_right ? run.right : run.left) = k;
                    // Overtaking is on the side of the oncoming traffic.
                    if (to_right == (hand_ < 0) && other.kind == LaneKind::Car) {
                        run.pass = std::abs(across) * (to_right ? 1.0f : -1.0f);
                    }
                } else if (run.pass == 0 && run.kind == LaneKind::Car && other.kind == LaneKind::Car &&
                           overtaking_at(s, run.direction, 0.5f)) {
                    run.pass = std::abs(across) * (to_right ? 1.0f : -1.0f);
                }
            }
        }
    }

    struct Incoming {
        std::uint32_t lane;
        std::uint8_t turns;
    };

    // The lanes of an arm that come in or go out, from the left to the right of those who drive on them.
    std::vector<std::uint32_t> lanes_of_arm(std::uint32_t junction, std::uint32_t arm, bool in) const {
        std::vector<std::uint32_t> out;
        for (std::uint32_t i = 0; i < out_.lanes.size(); ++i) {
            const LaneRun& l = out_.lanes[i];
            if (l.segment && (in ? l.to_junction == junction && l.arm_to == arm
                                 : l.from_junction == junction && l.arm_from == arm)) {
                out.push_back(i);
            }
        }
        std::sort(out.begin(), out.end(), [&](std::uint32_t a, std::uint32_t b) {
            const LaneRun &x = out_.lanes[a], &y = out_.lanes[b];
            return x.direction > 0 ? x.strip < y.strip : x.strip > y.strip;
        });
        return out;
    }

    void add_way(std::uint32_t junction, std::uint32_t from, std::uint32_t to, std::uint8_t turn) {
        LaneRun way;
        const LaneRun a = out_.lanes[from], b = out_.lanes[to];
        if (a.line.empty() || b.line.empty() ||
            std::any_of(a.next.begin(), a.next.end(), [&](std::uint32_t n) { return out_.lanes[n].to == to; })) {
            return;
        }
        const Vec2 p = a.line.points().back(), q = b.line.points().front();
        const Vec2 dp = a.line.direction(a.line.length()), dq = b.line.direction(0);
        const float reach = distance(p, q) * 0.38f;
        way.line = Line::of({p, p + dp * reach, q - dq * reach, q});
        if (way.line.empty()) { // the lanes touch
            way.line = Line({p - dp * 1.0f, q + dq * 1.0f});
        }
        way.kind = a.kind == b.kind ? a.kind : LaneKind::Car;
        way.turn = turn;
        way.width = std::min(a.width, b.width);
        // A turn is as fast as its radius lets it be, the straight way as fast as the roads.
        const float bend = std::abs(wrap(std::atan2(dq.y, dq.x) - std::atan2(dp.y, dp.x)));
        const float radius = way.line.length() / std::max(bend, 0.05f) / kMetre;
        way.speed = std::clamp(std::sqrt(2.2f * radius) * 3.6f, 8.0f, std::min(a.speed, b.speed));
        way.from = from;
        way.to = to;
        way.from_junction = way.to_junction = junction;
        way.arm_from = a.arm_to;
        way.arm_to = b.arm_from;
        way.points = on_ground(way.line, nullptr, &out_.junctions[junction]);
        way.next = {to};
        const auto index = static_cast<std::uint32_t>(out_.lanes.size());
        out_.lanes.push_back(std::move(way));
        out_.lanes[from].next.push_back(index);
    }

    void connect(std::uint32_t index) {
        const Junction& j = out_.junctions[index];
        const RoadNode& node = roads_.nodes[index];
        const auto n = static_cast<std::uint32_t>(j.arms.size());
        if (n < 2) {
            return;
        }
        const std::size_t meet = j.roads();
        const auto first_way = static_cast<std::uint32_t>(out_.lanes.size());
        std::vector<std::vector<std::uint32_t>> in(n), out(n);
        for (std::uint32_t a = 0; a < n; ++a) {
            in[a] = lanes_of_arm(index, a, true);
            out[a] = lanes_of_arm(index, a, false);
        }
        const auto turn_between = [&](std::uint32_t from, std::uint32_t to) {
            // Coming in is against the arm's way out.
            const float bend = wrap(j.arms[to].angle - (j.arms[from].angle + kPi));
            return std::pair{bend, std::abs(bend) < 0.7f ? model::kTurnStraight
                                   : bend > 0            ? model::kTurnLeft
                                                         : model::kTurnRight};
        };
        for (std::uint32_t a = 0; a < n; ++a) {
            // By hand first: those lanes go where they are told.
            std::vector<std::uint32_t> free_lanes;
            for (const std::uint32_t lane : in[a]) {
                const LaneRun l = out_.lanes[lane];
                bool manual = false;
                for (const model::RoadLink& link : node.links) {
                    if (link.from != l.segment || link.from_lane != l.strip) {
                        continue;
                    }
                    // To a single lane it goes as well as where it went before.
                    manual = manual || !holds_a_lane(roads_, link, node.id);
                    const std::uint32_t to = link.to ? out_.lane(link.to, link.to_lane) : kNone;
                    if (to != kNone && out_.lanes[to].from_junction == index) {
                        add_way(index, lane, to, turn_between(a, out_.lanes[to].arm_from).second);
                    }
                }
                if (!manual && !j.arms[a].single) {
                    free_lanes.push_back(lane);
                }
            }
            // The exits, by the way one has to turn.
            struct Exit {
                std::uint32_t arm;
                float bend;
                std::uint8_t turn;
            };
            std::vector<Exit> exits;
            for (std::uint32_t b = 0; b < n; ++b) {
                if (b == a || out[b].empty() || j.arms[b].single) {
                    continue;
                }
                const auto [bend, turn] = turn_between(a, b);
                exits.push_back({b, bend, turn});
            }
            if (exits.empty() || free_lanes.empty()) {
                continue;
            }
            // One exit alone is the straightest; a second "straight" one is a slight turn.
            const auto straightest = std::min_element(exits.begin(), exits.end(), [](const Exit& x, const Exit& y) {
                return std::abs(x.bend) < std::abs(y.bend);
            });
            for (Exit& e : exits) {
                if (&e != &*straightest && e.turn == model::kTurnStraight) {
                    e.turn = e.bend > straightest->bend ? model::kTurnLeft : model::kTurnRight;
                }
            }
            if (meet == 2) {
                exits.front().turn = model::kTurnStraight;
            }
            std::uint8_t possible = 0;
            for (const Exit& e : exits) {
                possible |= e.turn;
            }
            std::vector<std::uint32_t> cars, special;
            for (const std::uint32_t lane : free_lanes) {
                (out_.lanes[lane].kind == LaneKind::Car ? cars : special).push_back(lane);
            }
            const auto wanted = [&](std::uint32_t lane) {
                const LaneRun& l = out_.lanes[lane];
                return static_cast<std::uint8_t>(roads_.segment(l.segment)->lanes[l.strip].turns & possible);
            };
            std::vector<Incoming> allotted;
            const std::size_t count = cars.size();
            for (std::size_t k = 0; k < count; ++k) {
                std::uint8_t turns = wanted(cars[k]);
                if (!turns) {
                    const bool leftmost = k == 0, rightmost = k + 1 == count;
                    if (count == 1) {
                        turns = possible;
                    } else if (possible & model::kTurnStraight) {
                        const bool roomy = count >= 3 && j.control == JunctionControl::Signals;
                        turns = model::kTurnStraight;
                        if (leftmost && (possible & model::kTurnLeft)) {
                            turns = static_cast<std::uint8_t>(model::kTurnLeft | (roomy ? 0 : model::kTurnStraight));
                        }
                        if (rightmost && (possible & model::kTurnRight)) {
                            turns = model::kTurnRight | model::kTurnStraight;
                        }
                    } else { // a T from its foot: the left half goes left
                        turns = k * 2 < count ? model::kTurnLeft : model::kTurnRight;
                        turns = (turns & possible) ? turns : possible;
                    }
                }
                allotted.push_back({cars[k], turns});
            }
            for (const std::uint32_t lane : special) {
                const std::uint8_t turns = wanted(lane);
                allotted.push_back({lane, turns ? turns : possible});
            }
            for (const Exit& e : exits) {
                for (const bool bus : {false, true}) {
                    std::vector<std::uint32_t> from, to, to_cars;
                    for (const Incoming& i : allotted) {
                        if ((i.turns & e.turn) && (out_.lanes[i.lane].kind != LaneKind::Car) == bus) {
                            from.push_back(i.lane);
                        }
                    }
                    for (const std::uint32_t lane : out[e.arm]) {
                        (out_.lanes[lane].kind == LaneKind::Car ? to_cars : to).push_back(lane);
                    }
                    if (!bus) {
                        to = to_cars;
                        // Only a bus or emergency lane goes on there: that is no way for cars.
                    } else if (to.empty()) {
                        to = to_cars;
                    }
                    join(index, from, to, e.turn, meet == 2);
                }
            }
        }
        conflicts(first_way);
    }

    // Lanes side by side go to lanes side by side: a turn from its own side of the road, the straight
    // way from the kerb. Lanes that are too many join the last one.
    void join(std::uint32_t junction, const std::vector<std::uint32_t>& from, const std::vector<std::uint32_t>& to,
              std::uint8_t turn, bool through) {
        if (from.empty() || to.empty()) {
            return;
        }
        const bool from_left = turn == model::kTurnLeft || (turn == model::kTurnStraight && hand_ < 0);
        const auto side = [&](const std::vector<std::uint32_t>& l, std::size_t k) {
            k = std::min(k, l.size() - 1);
            return l[from_left ? k : l.size() - 1 - k];
        };
        for (std::size_t k = 0; k < from.size(); ++k) {
            add_way(junction, side(from, k), side(to, k), turn);
        }
        if (through) { // a road that gets wider: its new lanes branch off the last one
            for (std::size_t k = from.size(); k < to.size(); ++k) {
                add_way(junction, side(from, k), side(to, k), turn);
            }
        }
    }

    void conflicts(std::uint32_t first) {
        for (std::uint32_t i = first; i < out_.lanes.size(); ++i) {
            for (std::uint32_t k = i + 1; k < out_.lanes.size(); ++k) {
                LaneRun &a = out_.lanes[i], &b = out_.lanes[k];
                if (a.from == b.from) {
                    continue; // one behind the other
                }
                if (a.to == b.to || clearance(a.line, b.line, 0.5f * kMetre) < kConflict) {
                    a.conflicts.push_back(k);
                    b.conflicts.push_back(i);
                }
            }
        }
    }

    // --- People on foot ------------------------------------------------------------------------

    std::uint32_t walk_node(Vec2 p, float z) {
        out_.walk_nodes.push_back({p.x, p.y, z});
        return static_cast<std::uint32_t>(out_.walk_nodes.size() - 1);
    }

    void walk(Walkway w) {
        for (std::size_t i = 0; i + 1 < w.points.size(); ++i) {
            w.length += distance(flat(w.points[i]), flat(w.points[i + 1]));
        }
        out_.walkways.push_back(std::move(w));
    }

    void walkways() {
        // Per segment and side (0 left, 1 right of its curve): the walk nodes at its two ends.
        std::vector<std::array<std::array<std::uint32_t, 2>, 2>> ends(
            out_.segments.size(), {{{kNone, kNone}, {kNone, kNone}}});
        for (std::uint32_t i = 0; i < out_.segments.size(); ++i) {
            const SegmentShape& shape = out_.segments[i];
            const RoadSegment& s = roads_.segments[i];
            if (shape.line.empty()) {
                continue;
            }
            for (std::uint32_t k = 0; k < s.lanes.size(); ++k) {
                if (s.lanes[k].kind != LaneKind::Sidewalk) {
                    continue;
                }
                const float at = shape.section.middle(k);
                const std::size_t side = at > 0 ? 1 : 0;
                if (ends[i][side][0] != kNone) {
                    continue;
                }
                // From crossing to crossing: they join where a person steps on the road.
                const auto crossing_at = [&](bool at_a) {
                    const Junction& j = out_.junctions[out_.junction_of.at(at_a ? s.a : s.b)];
                    for (const Arm& a : j.arms) {
                        if (a.segment == s.id && a.at_a == at_a) {
                            return a.crossing ? kStopGap + kCrossingDepth / 2 : 0.0f;
                        }
                    }
                    return 0.0f;
                };
                Walkway w;
                const Line line = shape.line.part(shape.start + crossing_at(true), shape.end - crossing_at(false), at);
                if (line.empty()) {
                    continue;
                }
                w.points = on_ground(line, &shape, nullptr);
                w.a = walk_node(line.points().front(), w.points.front().z);
                w.b = walk_node(line.points().back(), w.points.back().z);
                ends[i][side] = {w.a, w.b};
                walk(std::move(w));
            }
        }
        out_.walk_gates.assign(out_.junctions.size(), kNone);
        for (std::uint32_t index = 0; index < out_.junctions.size(); ++index) {
            const Junction& j = out_.junctions[index];
            const std::size_t n = j.arms.size();
            // The walk node of an arm's left or right side, seen from the junction.
            const auto end = [&](const Arm& a, bool right) {
                return ends[a.shape][(right == a.at_a) ? 1 : 0][a.at_a ? 0 : 1];
            };
            for (std::uint32_t i = 0; i < n; ++i) {
                std::size_t beside = (i + 1) % n;
                while (beside != i && j.arms[beside].single) {
                    beside = (beside + 1) % n;
                }
                const Arm &a = j.arms[i], &b = j.arms[beside];
                if (a.single) {
                    continue;
                }
                const std::uint32_t left = end(a, false), right = end(a, true);
                if (out_.walk_gates[index] == kNone) {
                    out_.walk_gates[index] = right != kNone ? right : left;
                }
                if (a.crossing && left != kNone && right != kNone) {
                    Walkway w;
                    w.kind = Walkway::Kind::Crossing;
                    w.a = left, w.b = right;
                    w.junction = index, w.arm = i;
                    w.points = {out_.walk_nodes[left], out_.walk_nodes[right]};
                    walk(std::move(w));
                }
                const std::uint32_t on = end(b, true);
                if (j.roads() >= 2 && left != kNone && on != kNone && left != on) {
                    Walkway w;
                    w.kind = Walkway::Kind::Corner;
                    w.a = left, w.b = on;
                    w.junction = index, w.arm = i;
                    const Vec2 p = flat(out_.walk_nodes[left]), q = flat(out_.walk_nodes[on]);
                    const Vec2 dp = Vec2{std::cos(a.angle), std::sin(a.angle)} * -1.0f;
                    const Vec2 dq{std::cos(b.angle), std::sin(b.angle)};
                    const float reach = distance(p, q) * 0.38f;
                    const Line line = Line::of({p, p + dp * reach, q - dq * reach, q});
                    w.points = on_ground(line, nullptr, &j);
                    if (w.points.size() >= 2) {
                        walk(std::move(w));
                    }
                }
            }
        }
    }

    void problems() {
        const auto say = [&](std::uint32_t node, std::uint32_t segment, const char* text) {
            out_.problems.push_back({node, segment, text});
        };
        for (const std::uint32_t id : crowded_) {
            const RoadSegment& s = *roads_.segment(id);
            if (s.surface == model::RoadSurface::Hidden) {
                continue; // no kerbs that could run into each other
            }
            if (out_.junction(s.a)->real() || out_.junction(s.b)->real()) { // at a bend it is only rounded less
                say(0, id, "Too short for its junctions");
            }
        }
        for (std::size_t i = 0; i < out_.segments.size(); ++i) {
            const RoadSegment& s = roads_.segments[i];
            if (out_.segments[i].line.empty()) {
                say(0, s.id, "Has no length");
                continue;
            }
            // The tightest bend against the half width: the inner kerb would fold.
            const Line& line = out_.segments[i].line;
            const Section& c = out_.segments[i].section;
            const float half = std::max(c.right(), -c.left());
            for (float at = 2 * kMetre; at + 2 * kMetre < line.length(); at += 2 * kMetre) {
                const Vec2 a = line.direction(at - 2 * kMetre), b = line.direction(at + 2 * kMetre);
                const float bend = std::abs(std::atan2(cross(a, b), dot(a, b)));
                if (bend * half > 4 * kMetre) {
                    say(0, s.id, "Bends too tightly for its width");
                    break;
                }
            }
        }
        for (const LaneRun& l : out_.lanes) {
            if (l.segment && l.next.empty() && l.to_junction != kNone && out_.junctions[l.to_junction].arms.size() > 1) {
                say(out_.junctions[l.to_junction].node, l.segment, "A lane ends with no way on");
            }
        }
        out_.loose = loose_places(roads_, ground_);
        for (const Loose& l : out_.loose) {
            say(l.node, l.node ? 0 : l.segment, "Roads not connected");
        }
        for (std::size_t i = 0; i < out_.junctions.size(); ++i) {
            if (out_.junctions[i].arms.empty()) {
                say(out_.junctions[i].node, 0, "No road is joined here");
            }
            const model::RoadGate& gate = roads_.nodes[i].gate;
            if (gate.on && gate.cars.empty() && gate.buses.empty() && gate.people.empty()) {
                say(out_.junctions[i].node, 0, "The traffic has no vehicles yet");
            }
        }
    }

    const RoadNetwork& roads_;
    const Ground& ground_;
    int hand_;
    std::vector<std::uint32_t> crowded_;
    Layout out_;
};

} // namespace

Section Section::of(std::span<const RoadLane> lanes) {
    Section s;
    float kerb_from = 0, kerb_to = 0, at = 0;
    bool found = false;
    s.edges.push_back(0);
    for (const RoadLane& l : lanes) {
        const float width = std::clamp(l.width, kMinLaneWidth, kMaxLaneWidth) * kMetre;
        if (is_carriageway(l.kind)) {
            if (!found) {
                kerb_from = at;
                found = true;
            }
            kerb_to = at + width;
        }
        at += width;
        s.edges.push_back(at);
    }
    if (!found) {
        kerb_from = 0;
        kerb_to = at;
    }
    float middle = (kerb_from + kerb_to) / 2;
    // Between the last lane of one direction and the first of the other. Directions that change more than
    // once have no such line.
    std::size_t last = lanes.size();
    int changes = 0;
    float between = middle;
    for (std::size_t i = 0; i < lanes.size(); ++i) {
        if (!is_driven(lanes[i].kind) || lanes[i].direction == 0) {
            continue;
        }
        if (last < lanes.size() && lanes[last].direction * lanes[i].direction < 0) {
            ++changes;
            between = (s.edges[last + 1] + s.edges[i]) / 2;
        }
        last = i;
    }
    if (changes == 1) {
        middle = between;
    }
    for (float& e : s.edges) {
        e -= middle;
    }
    s.kerb_left = kerb_from - middle;
    s.kerb_right = kerb_to - middle;
    return s;
}

std::uint32_t Layout::lane(std::uint32_t segment, std::uint32_t strip) const {
    for (std::uint32_t i = 0; i < lanes.size(); ++i) {
        if (lanes[i].segment == segment && segment && lanes[i].strip == strip) {
            return i;
        }
    }
    return kNone;
}

const SegmentShape* Layout::shape(std::uint32_t segment) const {
    const auto at = segment_of.find(segment);
    return at == segment_of.end() ? nullptr : &segments[at->second];
}

const Junction* Layout::junction(std::uint32_t node) const {
    const auto at = junction_of.find(node);
    return at == junction_of.end() ? nullptr : &junctions[at->second];
}

Curve curve_of(const RoadNetwork& roads, const RoadSegment& s) {
    const RoadNode *a = roads.node(s.a), *b = roads.node(s.b);
    if (!a || !b) {
        return {};
    }
    const Vec2 from = a->position + s.end_a.shift, to = b->position + s.end_b.shift;
    return {from, from + s.handle_a, to + s.handle_b, to};
}

Layout lay_out(const RoadNetwork& roads, const Ground& ground) {
    return Builder(roads, ground).build();
}

float height_at(const SegmentShape& shape, float s, Vec2 at, const Ground& ground) {
    const float below = ground(at.x, at.y);
    if (!shape.lifted) {
        return below;
    }
    const float whole = std::max(1.0f, shape.line.length()), t = std::clamp(s / whole, 0.0f, 1.0f);
    const float eased = t * t * (3 - 2 * t);
    return std::max(below, shape.z_a + (shape.z_b - shape.z_a) * eased);
}

namespace {

// The signs a driver has passed, in the order they come.
template <class Use> void signs_before(const RoadSegment& s, int direction, float t, Use&& use) {
    std::vector<const model::RoadSign*> signs;
    for (const model::RoadSign& sign : s.signs) {
        if (sign.direction == direction && (direction > 0 ? sign.at <= t : sign.at >= t)) {
            signs.push_back(&sign);
        }
    }
    std::stable_sort(signs.begin(), signs.end(), [&](const auto* a, const auto* b) {
        return direction > 0 ? a->at < b->at : a->at > b->at;
    });
    for (const auto* sign : signs) {
        use(*sign);
    }
}

} // namespace

float speed_at(const RoadSegment& s, int direction, float t) {
    float speed = s.speed;
    signs_before(s, direction, t, [&](const model::RoadSign& sign) {
        if (sign.kind == RoadSignKind::Speed) {
            speed = sign.value;
        } else if (sign.kind == RoadSignKind::SpeedEnd) {
            speed = s.speed;
        }
    });
    return std::clamp(speed, 3.0f, 250.0f);
}

bool overtaking_at(const RoadSegment& s, int direction, float t) {
    int own = 0, against = 0;
    for (const RoadLane& l : s.lanes) {
        if (is_driven(l.kind)) {
            ++(l.direction == direction ? own : against);
        }
    }
    // By itself: on roads with one lane each way, and beside lanes of the same direction.
    const bool usual = own >= 2 || against == 1;
    bool may = s.overtaking == Choice::Auto ? usual : s.overtaking == Choice::On;
    signs_before(s, direction, t, [&](const model::RoadSign& sign) {
        if (sign.kind == RoadSignKind::NoOvertaking) {
            may = false;
        } else if (sign.kind == RoadSignKind::OvertakingEnd) {
            may = usual || s.overtaking == Choice::On;
        }
    });
    return may;
}

bool closed_to_traffic(const RoadSegment& s, int direction) {
    return std::any_of(s.signs.begin(), s.signs.end(), [&](const model::RoadSign& sign) {
        return sign.kind == RoadSignKind::NoEntry && sign.direction == direction;
    });
}

} // namespace oe::roads
