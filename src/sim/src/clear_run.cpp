// What a script needs to know to send a vehicle straight somewhere (docs/sim.md "Clear runs"):
// whether a strip of ground is free, and where roads meet and leave. Candidates are walked in a
// fully ordered list: the same map and query give the same answer.
#include "vehicle_math.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <tuple>
#include <vector>

namespace oe::sim {
namespace {

constexpr float kStep = 40;          // between tested poses; well under a car's length
constexpr float kAcross = 60;        // between the points tested across the strip
constexpr float kKerb = 25;          // lower things are driven over
constexpr float kRoof = 100;         // higher things are driven under
constexpr float kMaxSlope = 0.12f;
constexpr float kDeck = 10;          // ground this far above the terrain is a bridge deck
constexpr float kMaxRun = 20000;
constexpr float kMaxWidth = 2000;
constexpr float kArmLength = 250;    // a junction's arm is measured this far out
constexpr float kMinArm = 80;
constexpr std::size_t kMaxJunctions = 64;
constexpr std::size_t kMaxArms = 8;

std::optional<Vec3> unit_xy(Vec3 from, Vec3 to) {
    const float length = distance_xy(from, to);
    if (!(length > 1)) {
        return std::nullopt;
    }
    return Vec3{(to.x - from.x) / length, (to.y - from.y) / length, 0};
}

// The directions of the roads out of a node, each measured some way out so that short links do not
// decide it.
void arms_of(const RoadGraph& roads, std::uint32_t node, std::vector<Vec3>& out) {
    out.clear();
    const Vec3 from = roads.nodes()[node];
    for (const std::uint32_t first : roads.edges_at(node)) {
        const RoadEdge& start = roads.edges()[first];
        if (start.water) {
            continue;
        }
        std::uint32_t edge = first, at = start.a == node ? start.b : start.a;
        for (int hop = 0; hop < 16 && distance_xy(from, roads.nodes()[at]) < kArmLength; ++hop) {
            const auto way = unit_xy(from, roads.nodes()[at]);
            std::uint32_t next_edge = RoadGraph::kNone, next_node = RoadGraph::kNone;
            float best = 0.5f; // no sharper than 60 degrees: that would be another street
            for (const std::uint32_t i : roads.edges_at(at)) {
                const RoadEdge& e = roads.edges()[i];
                const std::uint32_t to = e.a == at ? e.b : e.a;
                if (i == edge || e.water || to == node) {
                    continue;
                }
                const auto on = unit_xy(roads.nodes()[at], roads.nodes()[to]);
                const float dot = !on ? 0.99f : !way ? 0.98f : on->x * way->x + on->y * way->y;
                if (dot > best) {
                    best = dot;
                    next_edge = i;
                    next_node = to;
                }
            }
            if (next_edge == RoadGraph::kNone) {
                break;
            }
            edge = next_edge;
            at = next_node;
        }
        const auto dir = unit_xy(from, roads.nodes()[at]);
        if (!dir || distance_xy(from, roads.nodes()[at]) < kMinArm) {
            continue;
        }
        const bool known = std::ranges::any_of(
            out, [&](const Vec3& a) { return a.x * dir->x + a.y * dir->y > 0.985f; });
        if (!known) {
            out.push_back(*dir);
        }
    }
}

struct Node {
    float distance = 0;
    std::uint32_t node = 0;
};

// Nodes with roads within `radius` of `centre`, nearest first.
std::vector<Node> road_nodes(const RoadGraph& roads, Vec3 centre, float radius) {
    std::vector<Node> found;
    for (std::uint32_t n = 0; n < roads.nodes().size(); ++n) {
        const float d = distance_xy(roads.nodes()[n], centre);
        const bool road = d <= radius && std::ranges::any_of(roads.edges_at(n), [&](std::uint32_t e) {
                              return !roads.edges()[e].water;
                          });
        if (road) {
            found.push_back({d, n});
        }
    }
    std::ranges::sort(found, [&](const Node& p, const Node& q) {
        const Vec3 a = roads.nodes()[p.node], b = roads.nodes()[q.node];
        return std::tie(p.distance, a.x, a.y, p.node) < std::tie(q.distance, b.x, b.y, q.node);
    });
    return found;
}

} // namespace

bool Simulation::clear_run(Vec3 from, Vec3 to, float width, ObjectId ignore) const {
    const float length = distance_xy(from, to);
    if (!finite(from) || !finite(to) || !(width > 0) || width > kMaxWidth || !(length <= kMaxRun)) {
        return false;
    }
    const Vec3 dir = unit_xy(from, to).value_or(Vec3{1, 0, 0});
    const Vec3 side{-dir.y, dir.x, 0};
    const float heading = std::atan2(dir.y, dir.x);
    const float half_width = width * 0.5f;

    // Vehicles standing on the ground around.
    std::vector<Obstacle> standing;
    for (const Mover& m : world_.movers()) {
        if (m.id == ignore || !m.vehicle_like() || m.speed != 0 || m.loaded_on || m.vehicle || !m.collides ||
            vehicle_body_moving(m.id) ||
            (world_.flags(m.slot) & (kHidden | kInVehicle | kInHouse | kUnplaced | kAirborne))) {
            continue;
        }
        const Vec3 p = world_.position(m.slot);
        const Obstacle box = footprint(world_, m, p, 0);
        if (distance_xy(p, from) <= length + half_width + box.half_length + box.half_width) {
            standing.push_back(box);
        }
    }

    const auto dry_land = [&](float x, float y) {
        if (grid_.empty()) {
            return true;
        }
        const auto cell = grid_.cell_at(x, y);
        return cell && grid_.type_of_cell(*cell) != NavGrid::kOutside && !grid_.water_cell(*cell) &&
               !grid_.water_under_street(*cell);
    };
    const int segments = std::max(1, static_cast<int>(std::ceil(length / kStep)));
    const float step = length / static_cast<float>(segments);
    const int lanes = std::max(1, static_cast<int>(std::ceil(width / kAcross)));
    float before = 0;
    for (int i = 0; i <= segments; ++i) {
        const Vec3 at = from + dir * (step * static_cast<float>(i));
        const float ground = ground_height(at.x, at.y);
        if (i > 0 && std::abs(ground - before) > kMaxSlope * step) {
            return false;
        }
        before = ground;
        for (int k = 0; k <= lanes; ++k) {
            const Vec3 p = at + side * (width * static_cast<float>(k) / static_cast<float>(lanes) - half_width);
            if (!dry_land(p.x, p.y) || ground_height(p.x, p.y) - terrain_height(p.x, p.y) > kDeck) {
                return false;
            }
        }
    }
    for (int i = 0; i < segments; ++i) {
        const Vec3 at = from + dir * (step * (static_cast<float>(i) + 0.5f));
        const float ground = ground_height(at.x, at.y);
        const Obstacle box{at.x, at.y, std::max(step * 0.5f, 1.0f), half_width, heading,
                           ground + kKerb, ground + kRoof, {}};
        bool blocked = false;
        static_obstacles_.near(at.x, at.y, box.half_length + half_width, [&](const Obstacle& o) {
            blocked = blocked || (o.id != ignore && !is_vehicle(o.id) && o.z_max > box.z_min &&
                                  o.z_min < box.z_max && overlaps(box, o));
        });
        blocked = blocked || std::ranges::any_of(standing, [&](const Obstacle& o) {
                      return std::abs(o.z_min - ground) < kRoof && overlaps(box, o);
                  });
        if (blocked) {
            return false;
        }
    }
    return true;
}

std::vector<Vec3> Simulation::road_junctions(Vec3 centre, float radius) const {
    std::vector<Vec3> out;
    if (!finite(centre) || !(radius > 0)) {
        return out;
    }
    std::vector<Vec3> arms;
    for (const Node& n : road_nodes(roads_, centre, radius)) {
        arms_of(roads_, n.node, arms);
        if (arms.size() < 3) {
            continue; // a bend or the end of a street
        }
        out.push_back(roads_.nodes()[n.node]);
        if (out.size() == kMaxJunctions) {
            break;
        }
    }
    return out;
}

std::vector<float> Simulation::road_arms(Vec3 at) const {
    std::vector<float> out;
    if (!finite(at)) {
        return out;
    }
    const std::vector<Node> near = road_nodes(roads_, at, std::numeric_limits<float>::max());
    if (near.empty()) {
        return out;
    }
    std::vector<Vec3> arms;
    arms_of(roads_, near.front().node, arms);
    for (std::size_t i = 0; i < arms.size() && i < kMaxArms; ++i) {
        out.push_back(std::atan2(arms[i].y, arms[i].x));
    }
    return out;
}

} // namespace oe::sim
