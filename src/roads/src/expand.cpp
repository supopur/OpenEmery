#include "oe/roads/expand.hpp"

#include "oe/roads/layout.hpp"
#include "oe/roads/routes.hpp"

#include <algorithm>
#include <cmath>

namespace oe::roads {
namespace {

using model::MapEntity;
using model::MapEntityKind;
using model::MapRoadRules;

constexpr std::size_t kMaxRoutes = 160; // of vehicles, and as many of people
constexpr std::size_t kMaxBays = 400;

// Fewer points where the line is nearly straight.
std::vector<Vec2> thinned(const std::vector<Vec2>& in, float within) {
    if (in.size() < 3) {
        return in;
    }
    std::vector<bool> keep(in.size(), false);
    keep.front() = keep.back() = true;
    const auto walk = [&](auto&& self, std::size_t a, std::size_t b) -> void {
        const Vec2 d = in[b] - in[a];
        const float l = std::max(1e-3f, length(d));
        float far = within;
        std::size_t at = 0;
        for (std::size_t i = a + 1; i < b; ++i) {
            const float t = std::clamp(dot(in[i] - in[a], d) / (l * l), 0.0f, 1.0f);
            if (const float off = distance(in[i], in[a] + d * t); off > far) {
                far = off;
                at = i;
            }
        }
        if (at) {
            keep[at] = true;
            self(self, a, at);
            self(self, at, b);
        }
    };
    walk(walk, 0, in.size() - 1);
    std::vector<Vec2> out;
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (keep[i]) {
            out.push_back(in[i]);
        }
    }
    return out;
}

class Expansion {
  public:
    explicit Expansion(model::Map& map)
        : map_(map), roads_(map.roads), ground_(ground_of(map.terrain)), layout_(lay_out(roads_, ground_)) {
        for (const auto& e : map.entities) {
            id_ = std::max(id_, e.id);
        }
        for (const auto& o : map.objects) {
            id_ = std::max(id_, o.id);
        }
    }

    void run() {
        for (std::size_t i = 0; i < roads_.segments.size(); ++i) {
            street(i);
            bays(i);
        }
        for (std::size_t i = 0; i < layout_.junctions.size(); ++i) {
            junction(i);
        }
        traffic();
    }

  private:
    MapEntity& add(MapEntityKind kind, std::string name) {
        MapEntity& e = map_.entities.emplace_back();
        e.kind = kind;
        e.id = ++id_;
        e.name = std::move(name);
        return e;
    }

    void street(std::size_t index) {
        const model::RoadSegment& s = roads_.segments[index];
        const SegmentShape& shape = layout_.segments[index];
        if (shape.line.empty() || count(s.lanes, LaneKind::Car, 0) + count(s.lanes, LaneKind::Bus, 0) +
                                          count(s.lanes, LaneKind::Emergency, 0) == 0) {
            return;
        }
        const Section& c = shape.section;
        const int hand = hand_of(roads_.left_hand);
        const bool single = one_way(s.lanes);
        float low = 1e30f, high = -1e30f; // of all driven lanes
        for (std::size_t i = 0; i < s.lanes.size(); ++i) {
            if (is_driven(s.lanes[i].kind)) {
                low = std::min(low, c.edges[i]);
                high = std::max(high, c.edges[i + 1]);
            }
        }
        // The line: between the directions, or along the middle of a one-way road.
        float line = (low + high) / 2;
        MapRoadRules rules;
        rules.left_hand = roads_.left_hand;
        rules.limit = s.speed * model::kRoadUnitsPerKmh;
        if (!single) {
            const std::size_t at = divider(s.lanes, hand);
            line = c.edges[std::min(at, c.edges.size() - 1)];
            if (at < s.lanes.size() && s.lanes[at].kind == LaneKind::Median) {
                line = c.middle(at);
                rules.divided = true;
            }
        }
        const auto lanes = [&](int direction, float& usual, float& priority, float& pass, bool& open) {
            // The usual lane is the one nearest to the kerb, the other end from the middle.
            float best = -1e30f;
            bool cars = false;
            for (std::size_t i = 0; i < s.lanes.size(); ++i) {
                const model::RoadLane& l = s.lanes[i];
                if (!is_driven(l.kind) || l.direction != direction) {
                    continue;
                }
                const float right = (c.middle(i) - line) * static_cast<float>(direction);
                const float outward = right * static_cast<float>(hand);
                if (l.kind == LaneKind::Car) {
                    if (!cars || outward > best) {
                        usual = right;
                        best = outward;
                    }
                    cars = true;
                } else {
                    priority = right;
                    if (!cars) {
                        usual = right;
                    }
                }
            }
            open = cars && !closed_to_traffic(s, direction);
            // Overtaking: the next lane inwards, else the nearest of the other direction.
            for (const int of : {direction, -direction}) {
                float nearest = 1e30f;
                for (std::size_t i = 0; i < s.lanes.size(); ++i) {
                    const float right = (c.middle(i) - line) * static_cast<float>(direction);
                    const float inward = (usual - right) * static_cast<float>(hand);
                    if (s.lanes[i].kind == LaneKind::Car && s.lanes[i].direction == of && inward > 1 && inward < nearest) {
                        nearest = inward;
                        pass = right;
                    }
                }
                if (nearest < 1e29f || rules.divided) {
                    break;
                }
            }
        };
        lanes(1, rules.forward_lane, rules.forward_priority, rules.forward_pass, rules.forward);
        lanes(-1, rules.backward_lane, rules.backward_priority, rules.backward_pass, rules.backward);
        MapEntity& e = add(MapEntityKind::Street, s.name);
        // From node to node, so that streets that meet share a point.
        const float in = std::min(shape.line.length() * 0.3f, std::max(shape.start, 1 * kMetre));
        const float out = std::max(shape.line.length() * 0.7f, std::min(shape.end, shape.line.length() - kMetre));
        // The end of a single lane lies beside the node.
        std::vector<Vec2> points{roads_.node(s.a)->position};
        const Line middle = shape.line.part(in, out, line); // named: the loop reads its points
        for (const Vec2 p : middle.points()) {
            points.push_back(p);
        }
        points.push_back(roads_.node(s.b)->position);
        for (const Vec2 p : thinned(points, 0.1f * kMetre)) {
            const auto near = shape.line.nearest(p);
            e.points.push_back({p.x, p.y, height_at(shape, near.s, p, ground_)});
        }
        const float half = std::max(high - line, line - low);
        e.widths.assign(e.points.size() - 1, half / 2); // stored: half of the half
        e.road = std::move(rules);
    }

    void bays(std::size_t index) {
        const model::RoadSegment& s = roads_.segments[index];
        const SegmentShape& shape = layout_.segments[index];
        if (shape.line.empty()) {
            return;
        }
        for (std::size_t i = 0; i < s.lanes.size(); ++i) {
            const LaneKind k = s.lanes[i].kind;
            if (k != LaneKind::Parking && k != LaneKind::AngledParking) {
                continue;
            }
            const float bay = (k == LaneKind::Parking ? 5.75f : 2.5f) * kMetre; // as painted
            const int n = static_cast<int>((shape.mark_end - shape.mark_start) / bay);
            const float first = (shape.mark_start + shape.mark_end - static_cast<float>(n) * bay) / 2;
            for (int b = 0; b < n && bays_ < kMaxBays; ++b, ++bays_) {
                const float s0 = first + bay * static_cast<float>(b), s1 = s0 + bay;
                MapEntity& e = add(MapEntityKind::VirtualObject, {});
                e.name = "parking_" + std::to_string(e.id);
                area(e, {shape.line.beside(s0, shape.section.edges[i]), shape.line.beside(s1, shape.section.edges[i]),
                         shape.line.beside(s1, shape.section.edges[i + 1]),
                         shape.line.beside(s0, shape.section.edges[i + 1])});
            }
        }
    }

    void area(MapEntity& e, std::initializer_list<Vec2> points) const {
        model::MapPolygon polygon;
        Aabb box{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        for (const Vec2 p : points) {
            const Vec3 v{p.x, p.y, ground_(p.x, p.y)};
            polygon.points.push_back(v);
            box.min = {std::min(box.min.x, v.x), std::min(box.min.y, v.y), std::min(box.min.z, v.z)};
            box.max = {std::max(box.max.x, v.x), std::max(box.max.y, v.y), std::max(box.max.z, v.z)};
        }
        polygon.bounds = box;
        e.bounds = box;
        e.area = std::move(polygon);
    }

    void junction(std::size_t index) {
        const Junction& j = layout_.junctions[index];
        const bool crossed = std::any_of(j.arms.begin(), j.arms.end(), [](const Arm& a) { return a.crossing; });
        if (!j.ruled() && !crossed) {
            return;
        }
        model::MapRoadJunction out;
        out.node = j.node;
        out.centre = {j.centre.x, j.centre.y, j.z};
        out.radius = j.radius;
        out.control = j.ruled() ? j.control : model::JunctionControl::None;
        const bool signals = j.control == model::JunctionControl::Signals && j.phases > 0;
        if (signals) {
            out.green.assign(static_cast<std::size_t>(j.phases), 0);
        }
        for (std::size_t i = 0; i < j.arms.size(); ++i) {
            const Arm& a = j.arms[i];
            const SegmentShape& shape = layout_.segments[a.shape];
            const float at = a.at_a ? a.stop : shape.line.length() - a.stop;
            const Vec2 way = shape.line.direction(at) * (a.at_a ? -1.0f : 1.0f);
            const Vec2 middle = mix(a.stop_left, a.stop_right, 0.5f);
            model::MapRoadArm arm;
            arm.inward = way;
            arm.rule = a.rule;
            if (a.lanes_in > 0) {
                arm.stop = {middle.x, middle.y, height_at(shape, at, middle, ground_)};
                arm.half_width = distance(a.stop_left, a.stop_right) / 2;
            } else {
                const Vec2 p = shape.line.point(at);
                arm.stop = {p.x, p.y, height_at(shape, at, p, ground_)};
            }
            if (signals && a.lanes_in > 0) {
                arm.group = static_cast<std::int32_t>(out.phases.size());
                out.phases.push_back(static_cast<std::uint8_t>(a.phase));
                float& green = out.green[static_cast<std::size_t>(a.phase)];
                green = std::max(green, a.green);
                const Vec2 deep = way * (0.25f * kMetre);
                area(add(MapEntityKind::VirtualObject, stop_line_name(j.node, i)),
                     {a.stop_left - deep, a.stop_right - deep, a.stop_right + deep, a.stop_left + deep});
            }
            out.arms.push_back(arm);
        }
        for (const Walkway& w : layout_.walkways) {
            if (w.kind != Walkway::Kind::Crossing || w.junction != index || w.points.size() < 2) {
                continue;
            }
            model::MapRoadCrossing c;
            c.a = w.points.front();
            c.b = w.points.back();
            c.half_width = 2 * kMetre;
            c.arm = static_cast<std::int32_t>(w.arm);
            c.signals = signals && j.walk_signals;
            out.crossings.push_back(c);
        }
        map_.road_junctions.push_back(std::move(out));
    }

    void traffic() {
        std::size_t vehicles = 0, people = 0;
        for (std::uint32_t g = 0; g < roads_.nodes.size(); ++g) {
            const model::RoadGate& gate = roads_.nodes[g].gate;
            if (!gate.on) {
                continue;
            }
            for (const bool bus : {false, true}) {
                const auto& choices = bus ? gate.buses : gate.cars;
                if (choices.empty()) {
                    continue;
                }
                const auto routes = routes_from(roads_, layout_, g, bus);
                for (const Route& r : routes) {
                    if (vehicles++ >= kMaxRoutes) {
                        return;
                    }
                    // The gate's vehicles are shared out among its ways; buses come more rarely.
                    const float share = static_cast<float>(routes.size()) * (bus ? 4.0f : 1.0f);
                    const std::string name = "road_" + std::to_string(r.from) + "_" + std::to_string(r.to) +
                                             (bus ? "_bus" : "");
                    MapEntity& path = add(MapEntityKind::Path, name);
                    path.points = r.points;
                    path.widths.assign(r.points.size() - 1, 0.0f); // driven exactly as drawn
                    MapRoadRules rules;
                    rules.left_hand = roads_.left_hand;
                    rules.limits = r.limits;
                    rules.passes = r.passes;
                    path.road = std::move(rules);
                    spawn(name, r.points.front(), choices, 1, gate.interval * share, gate.limit / share);
                }
            }
            if (gate.people.empty()) {
                continue;
            }
            const auto walks = walks_from(roads_, layout_, g);
            for (const WalkRoute& w : walks) {
                if (people++ >= kMaxRoutes) {
                    break;
                }
                const auto share = static_cast<float>(walks.size());
                const std::string name = "walk_" + std::to_string(w.from) + "_" + std::to_string(w.to);
                add(MapEntityKind::Path, name).points = w.points;
                spawn(name, w.points.front(), gate.people, 0, gate.people_interval * share, gate.limit / share);
            }
        }
    }

    void spawn(const std::string& path, Vec3 at, const std::vector<model::RoadSpawn>& choices, std::uint32_t kind,
               float interval, float limit) {
        MapEntity& e = add(MapEntityKind::SpawnPoint, path);
        e.reference = path;
        e.points = {at};
        e.spawn.kind = kind;
        e.spawn.interval = std::max(1.0f, interval);
        e.spawn.limit = std::max(1.0f, std::round(limit));
        e.spawn.active = 1;
        for (const auto& c : choices) {
            model::MapSpawnChoice choice;
            choice.prototype = c.prototype;
            choice.weight = c.weight;
            e.spawns.push_back(std::move(choice));
        }
    }

    model::Map& map_;
    const model::RoadNetwork roads_;
    Ground ground_;
    Layout layout_;
    std::uint32_t id_ = 0;
    std::size_t bays_ = 0;
};

} // namespace

Ground ground_of(const model::Heightfield& t) {
    if (t.width < 2 || t.height < 2 || !(t.spacing > 0) || t.heights.size() < std::size_t{t.width} * t.height) {
        return [](float, float) { return 0.0f; };
    }
    return [&t](float x, float y) {
        const float fx = std::clamp((x - t.origin.x) / t.spacing, 0.0f, static_cast<float>(t.width - 1));
        const float fy = std::clamp((y - t.origin.y) / t.spacing, 0.0f, static_cast<float>(t.height - 1));
        const auto c = std::min(static_cast<std::uint32_t>(fx), t.width - 2);
        const auto r = std::min(static_cast<std::uint32_t>(fy), t.height - 2);
        const float u = fx - static_cast<float>(c), v = fy - static_cast<float>(r);
        const float* h = t.heights.data() + std::size_t{r} * t.width + c;
        // On the two triangles the terrain is drawn with.
        const float z0 = h[0], z1 = h[t.width + 1];
        return u >= v ? z0 + (h[1] - z0) * u + (z1 - h[1]) * v : z0 + (z1 - h[t.width]) * u + (h[t.width] - z0) * v;
    };
}

std::string stop_line_name(std::uint32_t node, std::size_t arm) {
    return "traffic_" + std::to_string(node) + "_" + std::to_string(arm + 1);
}
std::string lamp_name(std::uint32_t node, std::size_t arm, float green) {
    return stop_line_name(node, arm) + "_" + std::to_string(std::max(1, static_cast<int>(std::lround(green))));
}

void expand(model::Map& map) {
    map.road_junctions.clear();
    if (!map.roads.empty()) {
        Expansion(map).run();
    }
}

} // namespace oe::roads
