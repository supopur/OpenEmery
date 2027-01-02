#pragma once
// Obstacles as rectangles on the ground, from collision shapes, and the vehicle planner that
// drives round them (docs/sim.md "Vehicles: leaving the road").

#include "oe/core/math.hpp"
#include "oe/model/collision.hpp"
#include "oe/sim/ids.hpp"

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace oe::sim {

// A rectangle on the ground with the heights it takes up.
struct Obstacle {
    float x = 0, y = 0;                  // centre
    float half_length = 0, half_width = 0;
    float heading = 0;                   // of the length
    float z_min = 0, z_max = 0;
    ObjectId id;
};

// The rectangle a shape of an object at `position` with `rotation` covers (a tilted shape: the
// box around it).
Obstacle obstacle_of(const model::CollisionShape& shape, Vec3 position, const Mat3& rotation, ObjectId id);

bool overlaps(const Obstacle& a, const Obstacle& b);
// How far the two boxes reach into each other, seen from above: the least shift along any of
// their axes that parts them. 0 or less when they do not overlap.
float overlap_depth(const Obstacle& a, const Obstacle& b);

// Obstacles by area.
class ObstacleSet {
  public:
    void clear();
    void add(const Obstacle& o);
    bool empty() const { return items_.empty(); }
    // Obstacles of a disabled id are in nobody's way (a hidden or removed object).
    void set_enabled(ObjectId id, bool enabled) {
        enabled ? void(off_.erase(id.value)) : void(off_.insert(id.value));
    }
    const std::vector<Obstacle>& items() const { return items_; }
    // Calls `fn(obstacle)` for those whose area comes near the point; an obstacle may come twice.
    template <typename Fn> void near(float x, float y, float radius, Fn&& fn) const {
        for (int cy = cell(y - radius); cy <= cell(y + radius); ++cy) {
            for (int cx = cell(x - radius); cx <= cell(x + radius); ++cx) {
                if (const auto it = cells_.find(key(cx, cy)); it != cells_.end()) {
                    for (const std::uint32_t i : it->second) {
                        if (off_.empty() || !off_.contains(items_[i].id.value)) {
                            fn(items_[i]);
                        }
                    }
                }
            }
        }
    }
    // Whether `box` touches one of them. `ignore`: the ids to pass through.
    bool blocked(const Obstacle& box, const std::vector<ObjectId>* ignore = nullptr) const;

  private:
    static int cell(float v);
    static std::uint64_t key(int x, int y);
    std::vector<Obstacle> items_;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells_;
    std::unordered_set<std::uint32_t> off_;
};

// Which ground around a point can be driven to from it, and how far that is: a flood over cells,
// each tried with the vehicle lying four ways, without its turning circle. Tells a yard's gate from
// its walls before a road is chosen.
class GroundFlood {
  public:
    using Free = std::function<bool(Vec3 position, float heading)>;
    GroundFlood(Vec3 from, float radius, const Free& free);
    float distance(Vec3 p) const; // below 0: not reached
    std::uint32_t tried() const { return tried_; } // poses asked for

  private:
    static constexpr float kCell = 60;
    float low_x_ = 0, low_y_ = 0;
    int side_ = 0;
    std::uint32_t tried_ = 0;
    std::vector<float> distance_;
};

struct VehiclePlanRequest {
    Vec3 start;
    float heading = 0;
    Vec3 goal;
    float turn_radius = 180;
    float goal_radius = 150;          // this close counts as there
    std::uint32_t budget = 40000;     // poses expanded at most
    // The cost per unit length of the vehicle standing at a pose, or below 0 where it cannot;
    // `on_road` says whether that is on a road (leaving one costs `kerb_cost` once).
    std::function<float(Vec3 position, float heading, bool& on_road)> ground;
    // Whether the vehicle can move between two poses near the start, where it may touch things and
    // `ground` allows for that. Optional.
    std::function<bool(Vec3 from, float from_heading, Vec3 to, float to_heading)> sweep;
    float kerb_cost = 2500;
    bool reverse = true;              // may back up (three-point turns)
    // When not empty, the goal is this line instead of `goal` (a route to rejoin): any point of it
    // within `goal_radius`, reached driving forwards and facing along it within
    // `goal_heading_tolerance` radians. Aiming at one point let the search loop round to reach it
    // facing any way, and the route on from there began with a hairpin.
    std::vector<Vec3> goal_line;
    float goal_heading_tolerance = 0.7f;
    std::vector<Vec3> corridor; // terrain guide only, never driven without checking the pose
    float min_ground_cost = 0; // lower bound on every passable ground sample
    bool off_road_goal = false; // no road reaches even the edge of the arrival area
};

struct VehiclePlanResult {
    bool reached = false;     // the goal; otherwise `points` ends as near as it got
    float end_distance = 0;   // from the last point to the goal
    std::vector<Vec3> points; // after the start, z = 0
    std::vector<bool> backwards; // per point: the leg to it is driven in reverse
    std::vector<float> headings; // per point: how the body stands there; between points it turns evenly
    std::uint32_t tried = 0;  // poses expanded, reached or not
    std::size_t goal_segment = 0; // with a goal line: the segment joined (from its point i to i + 1)
};

// Hybrid A*: arcs, forward and in reverse, no tighter than the turning circle. False when it gets no nearer.
bool plan_around(const VehiclePlanRequest& request, VehiclePlanResult& out,
                 std::vector<Vec3>* expanded = nullptr);

} // namespace oe::sim
