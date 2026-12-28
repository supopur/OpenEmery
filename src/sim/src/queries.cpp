#include "oe/sim/queries.hpp"

#include "oe/sim/simulation.hpp"
#include "oe/sim/world.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {

constexpr float kEyeHeight = 100;    // about 1.6 m
constexpr float kBlockerRadius = 50; // an object narrower than 1.6 m blocks no sight
constexpr float kBlockerCore = 0.7f; // of the circle around the bounds: about the inside of a square
// A vehicle's box may stick out further than its bounds' circle.
constexpr float kAreaMargin = 1000;
constexpr std::size_t kMaxRouteCache = 256;

struct GroupKind {
    SpatialGroup group;
    std::uint32_t bit;
};
constexpr GroupKind kGroups[] = {{SpatialGroup::Person, kQueryPersons},
                                 {SpatialGroup::Vehicle, kQueryVehicles},
                                 {SpatialGroup::House, kQueryHouses},
                                 {SpatialGroup::Object, kQueryObjects}};

bool passes(const World& world, std::uint32_t slot, const QueryFilter& filter) {
    if (world.flags(slot) & kUnplaced) return false;
    if ((filter.kinds & kQueryHidden) == 0 && (world.flags(slot) & kHidden) != 0) {
        return false;
    }
    if (filter.owner >= 0 && world.owner(slot).value != static_cast<std::uint32_t>(filter.owner)) {
        return false;
    }
    if (filter.exclude && world.id(slot) == filter.exclude) {
        return false;
    }
    if (filter.tag && !world.tags().has(world.id(slot), *filter.tag)) {
        return false;
    }
    return !filter.movers_only || world.mover_index(slot) != World::kNoSlot;
}

float ground_distance_sq(const SpatialIndex::Entry& e, Vec3 p) {
    const float dx = e.x - p.x, dy = e.y - p.y;
    return dx * dx + dy * dy;
}

bool nearer(const QueryHit& a, const QueryHit& b) {
    return a.distance_sq < b.distance_sq || (a.distance_sq == b.distance_sq && a.id.value < b.id.value);
}

// Calls fn(slot, distance_sq) for every match within the circle.
template <class Fn>
void for_radius(const World& world, Vec3 center, float radius, const QueryFilter& filter, Fn&& fn) {
    if (!(radius >= 0)) { // also NaN
        return;
    }
    const float r2 = radius * radius;
    for (const GroupKind& g : kGroups) {
        if ((filter.kinds & g.bit) == 0) {
            continue;
        }
        world.spatial().for_box(g.group, center.x - radius, center.y - radius, center.x + radius,
                                center.y + radius, [&](const SpatialIndex::Entry& e) {
                                    const float d = ground_distance_sq(e, center);
                                    if (d <= r2 && passes(world, e.slot, filter)) {
                                        fn(e.slot, d);
                                    }
                                });
    }
}

} // namespace

void query_radius(const World& world, Vec3 center, float radius, const QueryFilter& filter,
                  std::vector<QueryHit>& out) {
    out.clear();
    for_radius(world, center, radius, filter,
               [&](std::uint32_t slot, float d) { out.push_back({d, world.id(slot)}); });
    std::sort(out.begin(), out.end(), nearer);
}

std::size_t query_count(const World& world, Vec3 center, float radius, const QueryFilter& filter) {
    std::size_t n = 0;
    for_radius(world, center, radius, filter, [&](std::uint32_t, float) { ++n; });
    return n;
}

void query_nearest(const World& world, Vec3 from, float max_radius, const QueryFilter& filter,
                   std::size_t count, std::vector<QueryHit>& out) {
    out.clear();
    if (!(max_radius >= 0) || count == 0) {
        return;
    }
    const float max_sq = max_radius * max_radius;
    const SpatialIndex& index = world.spatial();
    const float cell = index.cell_size();
    const std::int32_t cx = cell_coord(from.x, cell), cy = cell_coord(from.y, cell);
    // How far a match may still be: the radius, or the worst one kept once there are enough.
    const auto limit = [&] { return out.size() < count ? max_sq : out.back().distance_sq; };
    const auto consider = [&](const SpatialIndex::Entry& e) {
        const float d = ground_distance_sq(e, from);
        if (!(d <= limit()) || !passes(world, e.slot, filter)) {
            return;
        }
        const QueryHit hit{d, world.id(e.slot)};
        const auto at = std::lower_bound(out.begin(), out.end(), hit, nearer);
        if (at != out.end() && at->id == hit.id) {
            return; // seen already (the walk over everything below)
        }
        out.insert(at, hit);
        if (out.size() > count) {
            out.pop_back();
        }
    };
    for (const GroupKind& g : kGroups) {
        if ((filter.kinds & g.bit) == 0 || index.cells(g.group) == 0) {
            continue;
        }
        // Rings of cells around the centre, until no further one can hold anything nearer.
        // Once that would look at more cells than there are, walk them all instead.
        const std::size_t budget = index.cells(g.group) * 2 + 16;
        std::size_t looked = 0;
        for (std::int32_t ring = 0;; ++ring) {
            const float gap = ring > 1 ? static_cast<float>(ring - 1) * cell : 0.0f;
            if (gap * gap > limit()) {
                break;
            }
            const auto visit = [&](std::int32_t x, std::int32_t y) {
                ++looked;
                if (const auto* entries = index.cell(g.group, x, y)) {
                    for (const auto& e : *entries) {
                        consider(e);
                    }
                }
            };
            if (ring == 0) {
                visit(cx, cy);
            } else {
                for (std::int32_t i = -ring; i <= ring; ++i) {
                    visit(cx + i, cy - ring);
                    visit(cx + i, cy + ring);
                }
                for (std::int32_t i = -ring + 1; i <= ring - 1; ++i) {
                    visit(cx - ring, cy + i);
                    visit(cx + ring, cy + i);
                }
            }
            if (looked > budget) {
                index.for_all(g.group, consider);
                break;
            }
        }
    }
}

void query_box(const World& world, Vec3 a, Vec3 b, const QueryFilter& filter, std::vector<QueryHit>& out) {
    out.clear();
    const float x0 = std::min(a.x, b.x), x1 = std::max(a.x, b.x);
    const float y0 = std::min(a.y, b.y), y1 = std::max(a.y, b.y);
    const Vec3 center{(x0 + x1) * 0.5f, (y0 + y1) * 0.5f, 0};
    for (const GroupKind& g : kGroups) {
        if ((filter.kinds & g.bit) == 0) {
            continue;
        }
        world.spatial().for_box(g.group, x0, y0, x1, y1, [&](const SpatialIndex::Entry& e) {
            if (e.x >= x0 && e.x <= x1 && e.y >= y0 && e.y <= y1 && passes(world, e.slot, filter)) {
                out.push_back({ground_distance_sq(e, center), world.id(e.slot)});
            }
        });
    }
    std::sort(out.begin(), out.end(), nearer);
}

bool line_of_sight(const World& world, Vec3 a, Vec3 b) {
    a.z += kEyeHeight;
    b.z += kEyeHeight;
    const float dx = b.x - a.x, dy = b.y - a.y, len_sq = dx * dx + dy * dy;
    bool blocked = false;
    for (const SpatialGroup group : {SpatialGroup::House, SpatialGroup::Object}) {
        const float reach = world.spatial().max_reach(group) * kBlockerCore;
        world.spatial().for_box(
            group, std::min(a.x, b.x) - reach, std::min(a.y, b.y) - reach, std::max(a.x, b.x) + reach,
            std::max(a.y, b.y) + reach, [&](const SpatialIndex::Entry& e) {
                if (blocked || (world.flags(e.slot) & (kHidden | kUnplaced)) != 0) {
                    return;
                }
                const float across = world.radius_xy(e.slot);
                if (group == SpatialGroup::Object && across < kBlockerRadius) {
                    return;
                }
                const float r = across * kBlockerCore;
                const float t = len_sq > 0
                                    ? std::clamp(((e.x - a.x) * dx + (e.y - a.y) * dy) / len_sq, 0.0f, 1.0f)
                                    : 0.0f;
                const float px = a.x + dx * t - e.x, py = a.y + dy * t - e.y;
                if (px * px + py * py >= r * r) {
                    return;
                }
                if (ground_distance_sq(e, a) <= r * r || ground_distance_sq(e, b) <= r * r) {
                    return; // one of the points is in it
                }
                const float all = world.radius(e.slot);
                const float height = 2 * std::sqrt(std::max(0.0f, all * all - across * across));
                if (a.z + (b.z - a.z) * t < world.position(e.slot).z + height) {
                    blocked = true;
                }
            });
    }
    return !blocked;
}

// --- Virtual objects ---------------------------------------------------------

void Simulation::query_virtual_objects(std::string_view name, std::optional<std::size_t> index,
                                       const QueryFilter& filter, std::vector<QueryHit>& out) const {
    out.clear();
    for (std::size_t i = 0; i < virtual_areas_.size(); ++i) {
        if (index ? *index != i : !is_virtual_object_named(i, name)) {
            continue;
        }
        const VirtualArea& area = virtual_areas_[i];
        if (area.polygon.empty()) {
            continue;
        }
        float x0 = area.polygon.front().x, x1 = x0, y0 = area.polygon.front().y, y1 = y0;
        for (const Vec3& p : area.polygon) {
            x0 = std::min(x0, p.x);
            x1 = std::max(x1, p.x);
            y0 = std::min(y0, p.y);
            y1 = std::max(y1, p.y);
        }
        const Vec3 center{(x0 + x1) * 0.5f, (y0 + y1) * 0.5f, 0};
        for (const GroupKind& g : kGroups) {
            if ((filter.kinds & g.bit) == 0) {
                continue;
            }
            const float reach = world_.spatial().max_reach(g.group) + kAreaMargin;
            world_.spatial().for_box(
                g.group, x0 - reach, y0 - reach, x1 + reach, y1 + reach, [&](const SpatialIndex::Entry& e) {
                    if (passes(world_, e.slot, filter) && touches_area(e.slot, i)) {
                        out.push_back({ground_distance_sq(e, center), world_.id(e.slot)});
                    }
                });
        }
    }
    // Several areas of one name make one place: an object in two of them counts once, at the
    // distance from the nearer one.
    std::sort(out.begin(), out.end(), [](const QueryHit& a, const QueryHit& b) {
        return a.id.value < b.id.value || (a.id == b.id && a.distance_sq < b.distance_sq);
    });
    out.erase(std::unique(out.begin(), out.end(),
                          [](const QueryHit& a, const QueryHit& b) { return a.id == b.id; }),
              out.end());
    std::sort(out.begin(), out.end(), nearer);
}

// --- Routes ------------------------------------------------------------------

float Simulation::driving_distance(ObjectId unit, Vec3 to) {
    const std::uint32_t s = world_.slot(unit);
    const Mover* mover = s == World::kNoSlot ? nullptr : world_.mover(unit);
    if (!mover || !std::isfinite(to.x) || !std::isfinite(to.y)) {
        return -1;
    }
    const Vec3 from = world_.position(s);
    if (route_cache_tick_ != tick_ || route_cache_.size() >= kMaxRouteCache) {
        route_cache_.clear();
        route_cache_tick_ = tick_;
    }
    const RouteKey key{from.x, from.y, to.x, to.y, mover->params.mover_class,
                       static_cast<bool>(mover->house), mover->heading, mover->speed,
                       mover->traffic, mover->chasing, road_user(*mover)};
    for (const RouteAnswer& known : route_cache_) {
        if (known.key == key) {
            return known.distance;
        }
    }
    // The route a move order would plan, on a stand-in for the unit's mover.
    route_probe_.slot = s;
    route_probe_.params = mover->params;
    route_probe_.house = mover->house;
    route_probe_.heading = mover->heading;
    route_probe_.speed = mover->speed;
    route_probe_.traffic = mover->traffic;
    route_probe_.chasing = mover->chasing;
    route_probe_.route.clear();
    probe_road_user_ = road_user(*mover);
    float distance = -1;
    if (plan_move(route_probe_, to) && !route_probe_.route.empty()) {
        Vec3 at = from;
        distance = 0;
        for (const Waypoint& point : route_probe_.route) {
            distance += distance_xy(at, point.position);
            at = point.position;
        }
    }
    route_cache_.push_back({key, distance});
    return distance;
}

std::vector<Vec3> Simulation::find_vehicle_route(ObjectId unit, Vec3 to) {
    std::vector<Vec3> points;
    const std::uint32_t s = world_.slot(unit);
    const Mover* mover = s == World::kNoSlot ? nullptr : world_.mover(unit);
    if (!mover || !mover->vehicle_like() || !std::isfinite(to.x) || !std::isfinite(to.y) || !std::isfinite(to.z)) {
        return points;
    }
    route_probe_.slot = s;
    route_probe_.params = mover->params;
    route_probe_.house = mover->house;
    route_probe_.heading = mover->heading;
    route_probe_.speed = mover->speed;
    route_probe_.traffic = mover->traffic;
    route_probe_.chasing = mover->chasing;
    route_probe_.route.clear();
    probe_road_user_ = road_user(*mover);
    if (plan_move(route_probe_, to)) {
        points.reserve(route_probe_.route.size());
        for (const Waypoint& point : route_probe_.route) {
            points.push_back(point.position);
        }
    }
    return points;
}

float Simulation::driving_time(ObjectId unit, Vec3 to) {
    const float distance = driving_distance(unit, to);
    const Mover* mover = world_.mover(unit);
    return distance >= 0 && mover && mover->params.max_speed > 0 ? distance / mover->params.max_speed : -1.0f;
}

ObjectId Simulation::nearest_by_road(Vec3 to, QueryFilter filter, int max_candidates) {
    filter.movers_only = true;
    const auto count = static_cast<std::size_t>(std::clamp(max_candidates, 1, kMaxRoadCandidates));
    query_nearest(world_, to, 1e30f, filter, count, road_candidates_);
    ObjectId best = kNoObject;
    float best_distance = 0;
    for (const QueryHit& hit : road_candidates_) {
        const float d = driving_distance(hit.id, to);
        if (d >= 0 && (!best || d < best_distance)) {
            best = hit.id;
            best_distance = d;
        }
    }
    return best;
}

} // namespace oe::sim
