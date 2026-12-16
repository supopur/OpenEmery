// OpenEmery OEQuery namespace (api/openemery/query.json): spatial and route queries for
// mod scripts (docs/modding/openemery-api.md, docs/sim.md "Spatial queries").
//
// All of them are reads of the simulation: no commands. Lists come nearest first. A null
// or deleted object, a virtual object that is none, or a number that is no distance finds
// nothing.
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/sim/queries.hpp"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace oe::legacy_api {
namespace {

using Severity = oe::script::ScriptMessage::Severity;

// Tags come with E3; until then they filter nothing, and the script is told once per game.
void check_tag(const char* tag) {
    static const sim::Simulation* told = nullptr;
    if (tag && *tag && told != bridge::simulation()) {
        told = bridge::simulation();
        oe::script::detail::script_output(Severity::Warning,
                                          "OEQuery: tag filters are not there yet; the tag is ignored");
    }
}

sim::QueryFilter filter_of(int kinds, const char* tag, int owner) {
    check_tag(tag);
    sim::QueryFilter filter;
    filter.kinds = static_cast<std::uint32_t>(kinds) & (sim::kQueryAllKinds | sim::kQueryHidden);
    filter.owner = owner;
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

} // namespace

namespace OEQuery {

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

} // namespace OEQuery
} // namespace oe::legacy_api
