#include "oe/sim/obstacles.hpp"

#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::sim {
namespace {

constexpr float kCellSize = 512;
constexpr float kTau = 2 * std::numbers::pi_v<float>;
constexpr int kHeadings = 32; // counted from the start's own heading
constexpr int kSharpest = 2;  // headings turned in one step on the turning circle
constexpr float kSpot = 48; // poses closer than this (and of one heading) count as one
constexpr float kReverseCost = 2;  // per unit, against driving forwards
constexpr float kGearCost = 200;   // stopping to change direction

// The nearest point of a line to `p`. Only poses close enough to join need the segment heading.
struct LinePoint {
    float distance = 1e30f;
    std::size_t segment = 0;
    Vec3 point;
    float heading(const std::vector<Vec3>& line) const {
        return heading_to(line[segment], line[segment + 1]);
    }
};
LinePoint line_distance(const std::vector<Vec3>& line, Vec3 p) {
    LinePoint best;
    for (std::size_t i = 0; i + 1 < line.size(); ++i) {
        const Vec3 a = line[i], b = line[i + 1];
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float length2 = dx * dx + dy * dy;
        if (length2 < 1) {
            continue;
        }
        const float t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / length2, 0.0f, 1.0f);
        const Vec3 q = lerp(a, b, t);
        const float d = distance_xy(p, q);
        if (d < best.distance) {
            best = {d, i, q};
        }
    }
    return best;
}

// The way to the goal round what stands there, ignoring the turning circle: what the search is
// steered by, so it looks round a long obstacle instead of pushing against it.
class WayToGoal {
  public:
    explicit WayToGoal(const VehiclePlanRequest& r) : goal_(r.goal), line_(r.goal_line) {
        constexpr float kAround = 2500;
        constexpr int kMaxSide = 128;
        float min_x = std::min(r.start.x, r.goal.x), max_x = std::max(r.start.x, r.goal.x);
        float min_y = std::min(r.start.y, r.goal.y), max_y = std::max(r.start.y, r.goal.y);
        for (const Vec3& p : line_) {
            min_x = std::min(min_x, p.x);
            max_x = std::max(max_x, p.x);
            min_y = std::min(min_y, p.y);
            max_y = std::max(max_y, p.y);
        }
        low_x_ = min_x - kAround;
        low_y_ = min_y - kAround;
        const float wide = max_x - min_x + 2 * kAround;
        const float high = max_y - min_y + 2 * kAround;
        cell_ = std::max(60.0f, std::max(wide, high) / kMaxSide);
        width_ = static_cast<int>(wide / cell_) + 1;
        height_ = static_cast<int>(high / cell_) + 1;
        distance_.assign(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_), -1.0f);
        price_.assign(distance_.size(), 0.0f);
        std::vector<std::pair<float, int>> open;
        std::vector<float> cost(distance_.size(), 1e30f);
        const auto later = [](const auto& a, const auto& b) { return a.first > b.first; };
        const auto seed = [&](Vec3 p) {
            const int cell = index(p);
            if (cell >= 0 && cost[static_cast<std::size_t>(cell)] > 0) {
                cost[static_cast<std::size_t>(cell)] = 0;
                open.emplace_back(0.0f, cell);
            }
        };
        if (line_.size() >= 2) { // every cell the line crosses is a goal
            for (std::size_t i = 0; i + 1 < line_.size(); ++i) {
                const float length = distance_xy(line_[i], line_[i + 1]);
                for (float t = 0; t <= length; t += cell_ * 0.5f) {
                    seed(lerp(line_[i], line_[i + 1], length > 0 ? t / length : 0));
                }
            }
            std::make_heap(open.begin(), open.end(), later);
        } else {
            seed(r.goal);
        }
        if (open.empty()) {
            return;
        }
        constexpr float kBeyond = 1500;
        const int start_x = static_cast<int>((r.start.x - low_x_) / cell_);
        const int start_y = static_cast<int>((r.start.y - low_y_) / cell_);
        while (!open.empty()) {
            std::pop_heap(open.begin(), open.end(), later);
            const auto [d, at] = open.back();
            open.pop_back();
            if (distance_[static_cast<std::size_t>(at)] >= 0) {
                continue;
            }
            distance_[static_cast<std::size_t>(at)] = d;
            // Once the start is reached, what lies much further from the goal than it does not
            // matter: asking the ground there cost more than the search itself.
            if (limit_ < 0 && std::abs(at % width_ - start_x) <= 2 && std::abs(at / width_ - start_y) <= 2) {
                limit_ = d + kBeyond;
            }
            if (limit_ >= 0 && d > limit_) {
                break;
            }
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int x = at % width_ + dx, y = at / width_ + dy;
                    if ((!dx && !dy) || x < 0 || y < 0 || x >= width_ || y >= height_) {
                        continue;
                    }
                    const int next = y * width_ + x;
                    const float side = cell_ * (dx && dy ? 1.41421356f : 1.0f);
                    if (distance_[static_cast<std::size_t>(next)] >= 0 ||
                        cost[static_cast<std::size_t>(next)] <= d + side) {
                        continue;
                    }
                    const Vec3 centre{low_x_ + (static_cast<float>(x) + 0.5f) * cell_,
                                      low_y_ + (static_cast<float>(y) + 0.5f) * cell_, r.goal.z};
                    bool road = false;
                    // Free with the vehicle lying one way or another, at what the search will pay
                    // there: an estimate in plain units made it look everywhere off the road first.
                    float& price = price_[static_cast<std::size_t>(next)];
                    // Not only at the middle of the cell: a gate is often narrower than one.
                    const float aside = cell_ / 3;
                    constexpr float kPlaces[5][2] = {{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                    for (int i = 0; i < 20 && price == 0; ++i) {
                        const auto& place = kPlaces[i / 4];
                        const Vec3 p{centre.x + place[0] * aside, centre.y + place[1] * aside, centre.z};
                        const float at_way = r.ground(p, static_cast<float>(i % 4) * kTau / 8, road);
                        price = at_way >= 0 ? std::max(at_way, 0.1f) : i == 19 ? -1.0f : 0.0f;
                    }
                    if (price < 0) {
                        continue;
                    }
                    const float total = d + side * price;
                    if (cost[static_cast<std::size_t>(next)] <= total) {
                        continue;
                    }
                    cost[static_cast<std::size_t>(next)] = total;
                    open.emplace_back(total, next);
                    std::push_heap(open.begin(), open.end(), later);
                }
            }
        }
    }
    // Whether the flood from the goal came near `p`: if not, something shuts one of them in.
    bool reaches(Vec3 p) const {
        for (int y = -2; y <= 2; ++y) {
            for (int x = -2; x <= 2; ++x) {
                const int at = index({p.x + static_cast<float>(x) * cell_, p.y + static_cast<float>(y) * cell_, 0});
                if (at >= 0 && distance_[static_cast<std::size_t>(at)] >= 0) {
                    return true;
                }
            }
        }
        return false;
    }
    float operator()(Vec3 p) const {
        const float straight = line_.size() >= 2 ? line_distance(line_, p).distance : distance_xy(p, goal_);
        const int at = index(p);
        const float round = at < 0 ? -1.0f : distance_[static_cast<std::size_t>(at)];
        if (round < 0) {
            return limit_ >= 0 ? std::max(straight, limit_) : straight * 4;
        }
        return std::max(straight, round);
    }

  private:
    int index(Vec3 p) const {
        const float x = (p.x - low_x_) / cell_, y = (p.y - low_y_) / cell_;
        if (!(x >= 0 && y >= 0 && x < static_cast<float>(width_) && y < static_cast<float>(height_))) {
            return -1;
        }
        return static_cast<int>(y) * width_ + static_cast<int>(x);
    }
    Vec3 goal_;
    const std::vector<Vec3>& line_;
    float low_x_ = 0, low_y_ = 0, cell_ = 100;
    int width_ = 0, height_ = 0;
    float limit_ = -1; // the map goes this far from the goal; below 0: as far as there is a way
    std::vector<float> distance_;
    std::vector<float> price_; // per cell: what a unit driven there costs; 0 not asked yet, below 0 blocked
};

} // namespace

GroundFlood::GroundFlood(Vec3 from, float radius, const Free& free) {
    side_ = 2 * static_cast<int>(std::ceil(radius / kCell)) + 1;
    low_x_ = from.x - static_cast<float>(side_) * kCell * 0.5f;
    low_y_ = from.y - static_cast<float>(side_) * kCell * 0.5f;
    distance_.assign(static_cast<std::size_t>(side_) * static_cast<std::size_t>(side_), -1.0f);
    std::vector<float> cost(distance_.size(), 1e30f); // below 0: known to be blocked
    std::vector<std::pair<float, int>> open;
    const auto later = [](const auto& a, const auto& b) { return a.first > b.first; };
    const int middle = side_ / 2 * side_ + side_ / 2;
    cost[static_cast<std::size_t>(middle)] = 0;
    open.emplace_back(0.0f, middle);
    while (!open.empty()) {
        std::pop_heap(open.begin(), open.end(), later);
        const auto [d, at] = open.back();
        open.pop_back();
        if (distance_[static_cast<std::size_t>(at)] >= 0) {
            continue;
        }
        distance_[static_cast<std::size_t>(at)] = d;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const int x = at % side_ + dx, y = at / side_ + dy;
                if ((!dx && !dy) || x < 0 || y < 0 || x >= side_ || y >= side_) {
                    continue;
                }
                const auto next = static_cast<std::size_t>(y * side_ + x);
                const float total = d + kCell * (dx && dy ? 1.41421356f : 1.0f);
                if (distance_[next] >= 0 || cost[next] <= total) {
                    continue;
                }
                if (cost[next] > 1e29f) {
                    const Vec3 centre{low_x_ + (static_cast<float>(x) + 0.5f) * kCell,
                                      low_y_ + (static_cast<float>(y) + 0.5f) * kCell, from.z};
                    bool any = false;
                    for (int way = 0; way < 4 && !any; ++way) {
                        ++tried_;
                        any = free(centre, static_cast<float>(way) * kTau / 8);
                    }
                    if (!any) {
                        cost[next] = -1;
                        continue;
                    }
                }
                cost[next] = total;
                open.emplace_back(total, static_cast<int>(next));
                std::push_heap(open.begin(), open.end(), later);
            }
        }
    }
}

float GroundFlood::distance(Vec3 p) const {
    const float x = (p.x - low_x_) / kCell, y = (p.y - low_y_) / kCell;
    if (!(x >= 0 && y >= 0 && x < static_cast<float>(side_) && y < static_cast<float>(side_))) {
        return -1;
    }
    return distance_[static_cast<std::size_t>(y) * static_cast<std::size_t>(side_) + static_cast<std::size_t>(x)];
}

Obstacle obstacle_of(const model::CollisionShape& shape, Vec3 position, const Mat3& rotation, ObjectId id) {
    const auto apply = [](const Mat3& m, Vec3 v) {
        return Vec3{m.m[0][0] * v.x + m.m[0][1] * v.y + m.m[0][2] * v.z,
                    m.m[1][0] * v.x + m.m[1][1] * v.y + m.m[1][2] * v.z,
                    m.m[2][0] * v.x + m.m[2][1] * v.y + m.m[2][2] * v.z};
    };
    const Vec3 centre = position + apply(rotation, shape.centre);
    // The shape's axes in the world, each times its half side.
    const Vec3 axis[3] = {apply(rotation, apply(shape.rotation, {shape.half.x, 0, 0})),
                          apply(rotation, apply(shape.rotation, {0, shape.half.y, 0})),
                          apply(rotation, apply(shape.rotation, {0, 0, shape.half.z}))};
    Obstacle o;
    o.id = id;
    o.x = centre.x;
    o.y = centre.y;
    const float half_z = std::abs(axis[0].z) + std::abs(axis[1].z) + std::abs(axis[2].z);
    o.z_min = centre.z - half_z;
    o.z_max = centre.z + half_z;
    const bool upright = std::abs(axis[0].z) + std::abs(axis[1].z) < 0.05f * (shape.half.x + shape.half.y);
    if (upright) {
        o.heading = std::atan2(axis[0].y, axis[0].x);
        o.half_length = std::hypot(axis[0].x, axis[0].y);
        o.half_width = std::hypot(axis[1].x, axis[1].y);
    } else {
        o.half_length = std::abs(axis[0].x) + std::abs(axis[1].x) + std::abs(axis[2].x);
        o.half_width = std::abs(axis[0].y) + std::abs(axis[1].y) + std::abs(axis[2].y);
    }
    return o;
}

bool overlaps(const Obstacle& a, const Obstacle& b) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    // Most pairs are far apart: a box lies within half_length + half_width of its centre.
    const float apart = a.half_length + a.half_width + b.half_length + b.half_width;
    if (dx * dx + dy * dy > apart * apart) {
        return false;
    }
    const float ac = std::cos(a.heading), as = std::sin(a.heading);
    const float bc = std::cos(b.heading), bs = std::sin(b.heading);
    const float axes[4][2] = {{ac, as}, {-as, ac}, {bc, bs}, {-bs, bc}};
    for (const auto& n : axes) {
        const float ra = a.half_length * std::abs(ac * n[0] + as * n[1]) +
                         a.half_width * std::abs(-as * n[0] + ac * n[1]);
        const float rb = b.half_length * std::abs(bc * n[0] + bs * n[1]) +
                         b.half_width * std::abs(-bs * n[0] + bc * n[1]);
        if (std::abs(dx * n[0] + dy * n[1]) > ra + rb) {
            return false;
        }
    }
    return true;
}

float overlap_depth(const Obstacle& a, const Obstacle& b) {
    const float ac = std::cos(a.heading), as = std::sin(a.heading);
    const float bc = std::cos(b.heading), bs = std::sin(b.heading);
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float axes[4][2] = {{ac, as}, {-as, ac}, {bc, bs}, {-bs, bc}};
    float least = 1e30f;
    for (const auto& n : axes) {
        const float ra = a.half_length * std::abs(ac * n[0] + as * n[1]) +
                         a.half_width * std::abs(-as * n[0] + ac * n[1]);
        const float rb = b.half_length * std::abs(bc * n[0] + bs * n[1]) +
                         b.half_width * std::abs(-bs * n[0] + bc * n[1]);
        least = std::min(least, ra + rb - std::abs(dx * n[0] + dy * n[1]));
    }
    return least;
}

int ObstacleSet::cell(float v) {
    return static_cast<int>(std::floor(std::clamp(v, -1e7f, 1e7f) / kCellSize));
}

std::uint64_t ObstacleSet::key(int x, int y) {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(y);
}

void ObstacleSet::clear() {
    items_.clear();
    cells_.clear();
    off_.clear();
}

void ObstacleSet::add(const Obstacle& o) {
    const float r = std::hypot(o.half_length, o.half_width);
    if (!std::isfinite(o.x) || !std::isfinite(o.y) || !std::isfinite(r) || r > 8000) {
        return;
    }
    const auto index = static_cast<std::uint32_t>(items_.size());
    items_.push_back(o);
    for (int cy = cell(o.y - r); cy <= cell(o.y + r); ++cy) {
        for (int cx = cell(o.x - r); cx <= cell(o.x + r); ++cx) {
            cells_[key(cx, cy)].push_back(index);
        }
    }
}

bool ObstacleSet::blocked(const Obstacle& box, const std::vector<ObjectId>* ignore) const {
    bool hit = false;
    near(box.x, box.y, std::hypot(box.half_length, box.half_width), [&](const Obstacle& o) {
        // A box with heights only meets what shares them (a bridge above, a kerb below).
        const bool level = box.z_max <= box.z_min || (o.z_max > box.z_min && o.z_min < box.z_max);
        if (!hit && level && overlaps(box, o) &&
            !(ignore && std::find(ignore->begin(), ignore->end(), o.id) != ignore->end())) {
            hit = true;
        }
    });
    return hit;
}

bool plan_around(const VehiclePlanRequest& request, VehiclePlanResult& out, std::vector<Vec3>* expanded) {
    out = {};
    if (!request.ground || !(request.turn_radius > 1)) {
        return false;
    }
    struct Node {
        Vec3 position;
        float cost;
        std::uint32_t parent;
        int heading;
        bool on_road;
        bool closed;
        int gear; // +1 forwards, -1 reverse, 0 the start
    };
    const float turn = kTau / kHeadings;
    const float step = std::max(request.turn_radius * turn * static_cast<float>(kSharpest), kSpot * 1.5f);
    // Headings are steps from the start's own, so the first arc begins as the vehicle stands and
    // every pose is one it can be driven through exactly (Simulation::manoeuvre).
    const auto angle = [&](float h) { return std::remainder(request.heading + h * turn, kTau); };
    const auto wrap = [](int h) { return (h % kHeadings + kHeadings) % kHeadings; };
    const auto key = [&](Vec3 p, int h, int gear) {
        const auto cx = static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(p.x / kSpot)) + (1 << 24));
        const auto cy = static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(p.y / kSpot)) + (1 << 24));
        return (cx << 36) | (cy << 8) | (gear < 0 ? 128u : 0u) | static_cast<std::uint64_t>(h);
    };
    const WayToGoal way(request);
    // Hopeless as far as the coarse map tells: look only for a way that gets nearer.
    const bool hopeful = way.reaches(request.start);
    const std::uint32_t budget = hopeful ? request.budget : std::min(request.budget, 6000u);
    const auto estimate = [&](Vec3 p, bool on_road) {
        // Without a way on the coarse map: near the Detour corridor, which is for a point.
        const float away = hopeful || request.corridor.empty() ? 0 : line_distance(request.corridor, p).distance;
        // Every road pose must still pay to leave the street for an off-road goal. Otherwise
        // the search tries thousands of ways to stay on the street before taking the first exit.
        const float exit = hopeful && on_road && request.off_road_goal ? request.kerb_cost : 0.f;
        return way(p) * 1.2f + std::min(away, 500.f) + exit;
    };

    std::vector<Node> nodes;
    std::unordered_map<std::uint64_t, std::uint32_t> at;
    std::vector<std::pair<float, std::uint32_t>> open;
    const auto later = [](const auto& a, const auto& b) { return a.first > b.first; };
    bool road = false;
    request.ground(request.start, request.heading, road);
    const int first = 0;
    nodes.push_back({request.start, 0, 0, first, road, false, 0});
    at.emplace(key(request.start, first, 1), 0);
    open.emplace_back(estimate(request.start, road), 0);

    const bool to_line = request.goal_line.size() >= 2;
    const auto goal_distance = [&](Vec3 p) {
        return to_line ? line_distance(request.goal_line, p).distance : distance_xy(p, request.goal);
    };
    const auto aligned = [&](float heading, float line_heading) {
        return std::abs(std::remainder(heading - line_heading, kTau)) <= request.goal_heading_tolerance;
    };
    std::uint32_t best = 0;
    float best_distance = goal_distance(request.start);
    const float start_distance = best_distance;
    std::uint32_t count = 0;
    while (!open.empty() && count < budget) {
        std::pop_heap(open.begin(), open.end(), later);
        const std::uint32_t current = open.back().second;
        open.pop_back();
        if (nodes[current].closed) {
            continue;
        }
        nodes[current].closed = true;
        ++count;
        const Node from = nodes[current];
        if (expanded) {
            expanded->push_back(from.position);
        }
        LinePoint joined;
        if (to_line) {
            joined = line_distance(request.goal_line, from.position);
        }
        const float d = to_line ? joined.distance : distance_xy(from.position, request.goal);
        if (d < best_distance) {
            best = current;
            best_distance = d;
        }
        // A turning step travels along the chord between its two headings.
        // Both that approach and the final pose must line up with the road.
        const auto joins_line = [&] {
            const float heading = joined.heading(request.goal_line);
            if (from.gear <= 0 || !aligned(angle(static_cast<float>(from.heading)), heading)) return false;
            const Vec3 delta = from.position - nodes[from.parent].position;
            return aligned(std::atan2(delta.y, delta.x), heading);
        };
        const bool there = d <= request.goal_radius && (!to_line || joins_line());
        if (there) {
            out.goal_segment = joined.segment;
            out.reached = true;
            best = current;
            best_distance = d;
            break;
        }
        for (const int gear : {1, -1}) {
            if (gear < 0 && !request.reverse) {
                continue;
            }
            for (const int bend : {0, 1, -1, kSharpest, -kSharpest}) {
                const int h = wrap(from.heading + bend);
                const float mid_angle = angle(static_cast<float>(from.heading) + static_cast<float>(bend) * 0.5f);
                const float along = step * static_cast<float>(gear);
                const Vec3 to{from.position.x + std::cos(mid_angle) * along,
                              from.position.y + std::sin(mid_angle) * along, from.position.z};
                const auto step_cost = [&](float factor) {
                    return from.cost + step * factor * (1 + 0.025f * static_cast<float>(std::abs(bend))) *
                                           (gear < 0 ? kReverseCost : 1.0f) +
                           (from.gear != 0 && from.gear != gear ? kGearCost : 0.0f);
                };
                // If even the cheapest step loses, neither footprint needs testing.
                const auto k = key(to, h, gear);
                const auto found = at.find(k);
                if (found != at.end() &&
                    (nodes[found->second].closed ||
                     nodes[found->second].cost <= step_cost(request.min_ground_cost))) {
                    continue;
                }
                bool on_road = false;
                const float factor = request.ground(to, angle(static_cast<float>(h)), on_road);
                if (factor < 0) {
                    continue;
                }
                const float cost = step_cost(factor) + (from.on_road && !on_road ? request.kerb_cost : 0.f);
                if (found != at.end() && nodes[found->second].cost <= cost) {
                    continue;
                }
                bool mid_road = false;
                if (request.ground(lerp(from.position, to, 0.5f), mid_angle, mid_road) < 0) {
                    continue;
                }
                if (request.sweep && !request.sweep(from.position, angle(static_cast<float>(from.heading)), to,
                                                    angle(static_cast<float>(h)))) {
                    continue;
                }
                const auto index = static_cast<std::uint32_t>(nodes.size());
                nodes.push_back({to, cost, current, h, on_road, false, gear});
                at[k] = index;
                open.emplace_back(cost + estimate(to, on_road), index);
                std::push_heap(open.begin(), open.end(), later);
            }
        }
    }
    out.tried = count;
    if (best == 0 || (!out.reached && best_distance > start_distance - 200)) {
        return false;
    }
    for (std::uint32_t i = best; i != 0; i = nodes[i].parent) {
        out.points.push_back(nodes[i].position);
        out.backwards.push_back(nodes[i].gear < 0);
        out.headings.push_back(angle(static_cast<float>(nodes[i].heading)));
    }
    std::reverse(out.points.begin(), out.points.end());
    std::reverse(out.backwards.begin(), out.backwards.end());
    std::reverse(out.headings.begin(), out.headings.end());
    if (out.reached && best_distance > 20) { // the last bit, if the vehicle fits there
        bool on_road = false;
        const Vec3 last = out.points.back();
        // Onto the line: a point a little ahead on it, so the car does not cut across to it.
        Vec3 goal = request.goal;
        float line_heading = 0;
        if (to_line) {
            const LinePoint j = line_distance(request.goal_line, last);
            line_heading = j.heading(request.goal_line);
            const Vec3 b = request.goal_line[j.segment + 1];
            const float rest = distance_xy(j.point, b);
            goal = rest > 1 ? lerp(j.point, b, std::min(1.0f, best_distance / rest)) : b;
            out.goal_segment = j.segment;
        }
        // One arc there: its chord lies half the turn off the heading it starts with.
        const float facing = out.headings.back(), rest = distance_xy(last, goal);
        const float half = std::remainder(std::atan2(goal.y - last.y, goal.x - last.x) - facing, kTau);
        // The optional final arc must not undo the alignment just found.
        if ((!to_line || (aligned(facing + half, line_heading) && aligned(facing + 2 * half, line_heading))) &&
            rest > 1 && std::abs(half) < 0.8f && 2 * std::sin(std::abs(half)) * request.turn_radius * 0.7f <= rest &&
            [&] {
                const int steps = std::max(2, static_cast<int>(std::ceil(rest / 36)));
                for (int i = 1; i <= steps; ++i) {
                    const float t = static_cast<float>(i) / static_cast<float>(steps);
                    if (request.ground(lerp(last, goal, t), facing + 2 * half * t, on_road) < 0) {
                        return false;
                    }
                }
                return true;
            }()) {
            out.points.push_back(goal);
            out.backwards.push_back(false);
            out.headings.push_back(std::remainder(facing + 2 * half, kTau));
            best_distance = 0;
        }
    }
    for (Vec3& p : out.points) {
        p.z = 0;
    }
    out.end_distance = best_distance;
    return true;
}

} // namespace oe::sim
