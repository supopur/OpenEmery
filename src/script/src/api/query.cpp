// OpenEmery OEQuery namespace (api/openemery/query.json): spatial and route queries for
// mod scripts (docs/modding/openemery-api.md, docs/sim.md "Spatial queries").
//
// All of them are reads of the simulation: no commands. Lists come nearest first. A null
// or deleted object, a virtual object that is none, or a number that is no distance finds
// nothing.
#include "api/bridge.hpp"

#include "legacy_api.hpp"
#include "oe/sim/queries.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

namespace oe::legacy_api {
namespace {

// NULL or "" asks for any tag. A tag nobody has been given finds nothing.
sim::QueryFilter filter_of(int kinds, const char* tag, int owner) {
    sim::QueryFilter filter;
    filter.kinds = static_cast<std::uint32_t>(kinds) & (sim::kQueryAllKinds | sim::kQueryHidden);
    filter.owner = owner;
    if (const sim::Simulation* s = bridge::simulation(); s && tag && *tag) {
        filter.tag = s->world().data().key_id(tag);
    }
    return filter;
}

// The last query's matches: queries run on the simulation's thread only.
std::vector<sim::QueryHit>& hits() {
    static std::vector<sim::QueryHit> kept;
    kept.clear();
    return kept;
}

GameObjectList list_of(const std::vector<sim::QueryHit>& found) {
    std::vector<bridge::HandleItem> items;
    items.reserve(found.size());
    for (const sim::QueryHit& hit : found) {
        items.push_back({bridge::kObject, hit.id.value});
    }
    GameObjectList out;
    std::tie(out.oe_list_id_, out.oe_list_gen_) = bridge::alloc_list(std::move(items));
    return out;
}

sim::ObjectId object_of(const GameObject* object) {
    return object && bridge::valid_ptr(object) ? bridge::as_object(*object) : sim::kNoObject;
}

bool finite(const oe::Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

std::vector<oe::Vec3> junctions(const Vector& centre, float radius) {
    const sim::Simulation* s = bridge::simulation();
    const oe::Vec3 at = bridge::vec_from_legacy(centre);
    if (!s || !finite(at) || !std::isfinite(radius) || radius <= 0.0f) {
        return {};
    }
    return s->road_junctions(at, radius);
}

std::vector<float> arms(const Vector& near_point) {
    const sim::Simulation* s = bridge::simulation();
    const oe::Vec3 at = bridge::vec_from_legacy(near_point);
    if (!s || !finite(at)) {
        return {};
    }
    return s->road_arms(at);
}

} // namespace

namespace OEQuery {

Vector NearestRoadPoint(const Vector& position) {
    if (const auto* sim = bridge::simulation()) {
        const auto p = bridge::vec_from_legacy(position);
        if (std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z)) {
            if (const auto road = sim->roads().nearest(p, false, 50000.0f)) {
                return bridge::vec_to_legacy(road->point);
            }
        }
    }
    return position;
}

GameObjectList InRadius(const Vector& center, float radius, int kinds, const char* tag, int owner) {
    auto& found = hits();
    const sim::QueryFilter filter = filter_of(kinds, tag, owner);
    if (const sim::Simulation* s = bridge::simulation()) {
        sim::query_radius(s->world(), bridge::vec_from_legacy(center), radius, filter, found);
    }
    return list_of(found);
}

GameObject* Nearest(const Vector& from, float max_radius, int kinds, const char* tag, GameObject* exclude,
                    int owner) {
    auto& found = hits();
    sim::QueryFilter filter = filter_of(kinds, tag, owner);
    filter.exclude = object_of(exclude);
    if (const sim::Simulation* s = bridge::simulation()) {
        sim::query_nearest(s->world(), bridge::vec_from_legacy(from), max_radius, filter, 1, found);
    }
    return bridge::borrow_game_object(found.empty() ? sim::kNoObject : found.front().id);
}

GameObjectList InBox(const Vector& min, const Vector& max, int kinds, const char* tag, int owner) {
    auto& found = hits();
    const sim::QueryFilter filter = filter_of(kinds, tag, owner);
    if (const sim::Simulation* s = bridge::simulation()) {
        sim::query_box(s->world(), bridge::vec_from_legacy(min), bridge::vec_from_legacy(max), filter, found);
    }
    return list_of(found);
}

GameObjectList InVirtualObject(const char* name, int kinds, const char* tag, int owner) {
    auto& found = hits();
    const sim::QueryFilter filter = filter_of(kinds, tag, owner);
    if (const sim::Simulation* s = bridge::simulation(); s && name) {
        s->query_virtual_objects(name, std::nullopt, filter, found);
    }
    return list_of(found);
}

GameObjectList InVirtualObject(Actor* area, int kinds, const char* tag, int owner) {
    auto& found = hits();
    const sim::QueryFilter filter = filter_of(kinds, tag, owner);
    if (const sim::Simulation* s = bridge::simulation(); s && area && bridge::valid_ptr(area)) {
        if (const auto index = bridge::as_area(*area)) {
            s->query_virtual_objects({}, index, filter, found);
        }
    }
    return list_of(found);
}

int Count(const Vector& center, float radius, int kinds, const char* tag, int owner) {
    const sim::QueryFilter filter = filter_of(kinds, tag, owner);
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return 0;
    }
    const std::size_t n = sim::query_count(s->world(), bridge::vec_from_legacy(center), radius, filter);
    return static_cast<int>(std::min<std::size_t>(n, INT_MAX));
}

bool LineOfSight(const Vector& a, const Vector& b) {
    const sim::Simulation* s = bridge::simulation();
    return s && sim::line_of_sight(s->world(), bridge::vec_from_legacy(a), bridge::vec_from_legacy(b));
}

float DrivingDistance(GameObject* vehicle, const Vector& to) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = object_of(vehicle);
    return s && id ? s->driving_distance(id, bridge::vec_from_legacy(to)) : -1.0f;
}

float DrivingTime(GameObject* vehicle, const Vector& to) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = object_of(vehicle);
    return s && id ? s->driving_time(id, bridge::vec_from_legacy(to)) : -1.0f;
}

GameObject* NearestByRoad(const Vector& to, int kinds, const char* tag, int max_candidates, int owner) {
    const sim::QueryFilter filter = filter_of(kinds, tag, owner);
    sim::Simulation* s = bridge::simulation();
    return bridge::borrow_game_object(
        s ? s->nearest_by_road(bridge::vec_from_legacy(to), filter, max_candidates) : sim::kNoObject);
}

bool IsClearRun(const Vector& from, const Vector& to, float width, GameObject* ignore) {
    const sim::Simulation* s = bridge::simulation();
    const oe::Vec3 a = bridge::vec_from_legacy(from);
    const oe::Vec3 b = bridge::vec_from_legacy(to);
    return s && finite(a) && finite(b) && std::isfinite(width) && s->clear_run(a, b, width, object_of(ignore));
}

int JunctionCount(const Vector& centre, float radius) {
    return static_cast<int>(junctions(centre, radius).size());
}

Vector Junction(const Vector& centre, float radius, int index) {
    const std::vector<oe::Vec3> found = junctions(centre, radius);
    if (index < 0 || static_cast<std::size_t>(index) >= found.size()) {
        return centre;
    }
    return bridge::vec_to_legacy(found[static_cast<std::size_t>(index)]);
}

int RoadArmCount(const Vector& at) {
    return static_cast<int>(arms(at).size());
}

float RoadArm(const Vector& at, int index) {
    const std::vector<float> found = arms(at);
    if (index < 0 || static_cast<std::size_t>(index) >= found.size()) {
        return 0.0f;
    }
    return found[static_cast<std::size_t>(index)];
}

} // namespace OEQuery
} // namespace oe::legacy_api
