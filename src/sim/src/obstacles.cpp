#include "oe/sim/obstacles.hpp"

#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::sim {
namespace {

constexpr float kCellSize = 512;
constexpr float kTau = 2 * std::numbers::pi_v<float>;
constexpr int kHeadings = 16;
constexpr float kSpot = 48; // poses closer than this (and of one heading) count as one
constexpr float kReverseCost = 2;  // per unit, against driving forwards
constexpr float kGearCost = 200;   // stopping to change direction

// The way to the goal round what stands there, ignoring the turning circle: what the search is
// steered by, so it looks round a long obstacle instead of pushing against it.
class WayToGoal {
  public:
    explicit WayToGoal(const VehiclePlanRequest& r) : goal_(r.goal) {
        constexpr float kAround = 2500;
        constexpr int kMaxSide = 128;
        low_x_ = std::min(r.start.x, r.goal.x) - kAround;
        low_y_ = std::min(r.start.y, r.goal.y) - kAround;
        const float wide = std::abs(r.start.x - r.goal.x) + 2 * kAround;
        const float high = std::abs(r.start.y - r.goal.y) + 2 * kAround;
        cell_ = std::max(100.0f, std::max(wide, high) / kMaxSide);
        width_ = static_cast<int>(wide / cell_) + 1;
        height_ = static_cast<int>(high / cell_) + 1;
        distance_.assign(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_), -1.0f);
        std::vector<std::pair<float, int>> open;
        std::vector<float> cost(distance_.size(), 1e30f);
        const auto later = [](const auto& a, const auto& b) { return a.first > b.first; };
        const int first = index(r.goal);
        if (first < 0) {
            return;
        }
        cost[static_cast<std::size_t>(first)] = 0;
        open.emplace_back(0.0f, first);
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
                    const int x = at % width_ + dx, y = at / width_ + dy;
                    if ((!dx && !dy) || x < 0 || y < 0 || x >= width_ || y >= height_) {
                        continue;
                    }
                    const int next = y * width_ + x;
                    const float total = d + cell_ * (dx && dy ? 1.41421356f : 1.0f);
                    if (distance_[static_cast<std::size_t>(next)] >= 0 || cost[static_cast<std::size_t>(next)] <= total) {
                        continue;
                    }
                    const Vec3 centre{low_x_ + (static_cast<float>(x) + 0.5f) * cell_,
                                      low_y_ + (static_cast<float>(y) + 0.5f) * cell_, r.goal.z};
                    bool road = false;
                    // Free with the vehicle lying either way.
                    if (r.ground(centre, 0, road) < 0 && r.ground(centre, kTau / 4, road) < 0) {
                        continue;
                    }
                    cost[static_cast<std::size_t>(next)] = total;
                    open.emplace_back(total, next);
                    std::push_heap(open.begin(), open.end(), later);
                }
            }
        }
    }
    float operator()(Vec3 p) const {
        const float straight = distance_xy(p, goal_);
        const int at = index(p);
        const float round = at < 0 ? -1.0f : distance_[static_cast<std::size_t>(at)];
        return round < 0 ? straight * 2 : std::max(straight, round);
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
    float low_x_ = 0, low_y_ = 0, cell_ = 100;
    int width_ = 0, height_ = 0;
    std::vector<float> distance_;
};

} // namespace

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
    const float ac = std::cos(a.heading), as = std::sin(a.heading);
    const float bc = std::cos(b.heading), bs = std::sin(b.heading);
    const float dx = b.x - a.x, dy = b.y - a.y;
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
    const float step = std::max(request.turn_radius * turn, kSpot * 1.5f);
    const auto wrap = [](int h) { return (h % kHeadings + kHeadings) % kHeadings; };
    const auto key = [&](Vec3 p, int h, int gear) {
        const auto cx = static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(p.x / kSpot)) + (1 << 24));
        const auto cy = static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(p.y / kSpot)) + (1 << 24));
        return (cx << 36) | (cy << 8) | (gear < 0 ? 128u : 0u) | static_cast<std::uint64_t>(h);
    };
    const WayToGoal way(request);
    const auto estimate = [&](Vec3 p) { return way(p) * 1.2f; };

    std::vector<Node> nodes;
    std::unordered_map<std::uint64_t, std::uint32_t> at;
    std::vector<std::pair<float, std::uint32_t>> open;
    const auto later = [](const auto& a, const auto& b) { return a.first > b.first; };
    bool road = false;
    request.ground(request.start, request.heading, road);
    const int first = wrap(static_cast<int>(std::lround(request.heading / turn)));
    nodes.push_back({request.start, 0, 0, first, road, false, 0});
    at.emplace(key(request.start, first, 1), 0);
    open.emplace_back(estimate(request.start), 0);

    std::uint32_t best = 0;
    float best_distance = distance_xy(request.start, request.goal);
    const float start_distance = best_distance;
    std::uint32_t count = 0;
    while (!open.empty() && count < request.budget) {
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
        const float d = distance_xy(from.position, request.goal);
        if (d < best_distance) {
            best = current;
            best_distance = d;
        }
        if (d <= request.goal_radius) {
            out.reached = true;
            best = current;
            best_distance = d;
            break;
        }
        for (const int gear : {1, -1}) {
            if (gear < 0 && !request.reverse) {
                continue;
            }
            for (const int bend : {0, 1, -1}) {
                const int h = wrap(from.heading + bend);
                const float mid_angle = (static_cast<float>(from.heading) + static_cast<float>(bend) * 0.5f) * turn;
                const float along = step * static_cast<float>(gear);
                const Vec3 to{from.position.x + std::cos(mid_angle) * along,
                              from.position.y + std::sin(mid_angle) * along, from.position.z};
                bool on_road = false;
                const float factor = request.ground(to, static_cast<float>(h) * turn, on_road);
                bool mid_road = false;
                if (factor < 0 || request.ground(lerp(from.position, to, 0.5f), mid_angle, mid_road) < 0) {
                    continue;
                }
                const float cost = from.cost + step * factor * (bend != 0 ? 1.05f : 1.0f) * (gear < 0 ? kReverseCost : 1.0f) +
                                   (from.gear != 0 && from.gear != gear ? kGearCost : 0.0f) +
                                   (from.on_road && !on_road ? request.kerb_cost : 0.0f);
                const auto k = key(to, h, gear);
                const auto found = at.find(k);
                if (found != at.end() && (nodes[found->second].closed || nodes[found->second].cost <= cost)) {
                    continue;
                }
                const auto index = static_cast<std::uint32_t>(nodes.size());
                nodes.push_back({to, cost, current, h, on_road, false, gear});
                at[k] = index;
                open.emplace_back(cost + estimate(to), index);
                std::push_heap(open.begin(), open.end(), later);
            }
        }
    }
    if (best == 0 || (!out.reached && best_distance > start_distance - 200)) {
        return false;
    }
    for (std::uint32_t i = best; i != 0; i = nodes[i].parent) {
        out.points.push_back(nodes[i].position);
        out.backwards.push_back(nodes[i].gear < 0);
    }
    std::reverse(out.points.begin(), out.points.end());
    std::reverse(out.backwards.begin(), out.backwards.end());
    if (out.reached && best_distance > 20) { // the last bit, if the vehicle fits there
        bool on_road = false;
        const Vec3 last = out.points.back();
        const float bearing = std::atan2(request.goal.y - last.y, request.goal.x - last.x);
        const float facing = static_cast<float>(nodes[best].heading) * turn;
        if (std::abs(std::remainder(bearing - facing, kTau)) < 1.05f &&
            request.ground(request.goal, bearing, on_road) >= 0) {
            out.points.push_back(request.goal);
            out.backwards.push_back(false);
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
