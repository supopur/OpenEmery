// Actor, GameObject base/identity, ActorList, GameObjectList, FireObjectList and Game lookups.
#include "api/bridge.hpp"

#include "legacy_api.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <tuple>
#include <utility>
#include <vector>

namespace oe::legacy_api {
namespace {

// Store fire-child user data on the parent object so deleting it also releases all child flags.
std::optional<std::pair<sim::DataOwner, std::string>> user_data_key(const Actor& actor) {
    if (bridge::as_area(actor)) {
        return std::pair{sim::DataOwner::area(actor.oe_id_), std::string{"oe.user_data"}};
    }
    if (bridge::as_spawn(actor)) {
        return std::pair{sim::DataOwner::global(), "oe.spawn_user_data." + std::to_string(actor.oe_id_)};
    }
    if (bridge::as_path(actor)) {
        return std::pair{sim::DataOwner::global(), "oe.path_user_data." + std::to_string(actor.oe_id_)};
    }
    if (bridge::as_trigger(actor)) {
        return std::pair{sim::DataOwner::global(), "oe.trigger_user_data." + std::to_string(actor.oe_id_)};
    }
    if (const auto id = bridge::as_fire(actor)) {
        const auto& fire = bridge::simulation()->fire();
        const auto info = fire.fire(id);
        if (!info) return std::nullopt;
        if (!info->object) { // a map FireObject of its own
            return std::pair{sim::DataOwner::global(), "oe.map_fire_user_data." + std::to_string(id.value)};
        }
        // Key names are interned for the whole game. Reuse them across temporary objects.
        const auto count = fire.num_fire_children(info->object);
        for (std::size_t i = 0; i < count; ++i) {
            if (fire.fire_child(info->object, i) == id) {
                return std::pair{sim::DataOwner::of(info->object), "oe.fire_user_data." + std::to_string(i)};
            }
        }
        // A fire of the object that is not one of its fire children.
        return std::pair{sim::DataOwner::of(info->object), std::string{"oe.fire_user_data.own"}};
    }
    return std::nullopt;
}

std::vector<bridge::HandleItem> collect_actors(const char* name_filter, std::optional<ActorType> type_filter) {
    std::vector<bridge::HandleItem> out;
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return out;
    }
    const bool check_name = name_filter != nullptr;
    const std::string_view name = check_name ? std::string_view(name_filter) : std::string_view{};
    const auto want_kind = type_filter ? bridge::kind_from_actor_type(*type_filter) : std::nullopt;
    const bool want_objs = !type_filter || want_kind.has_value();
    const bool want_fires = !type_filter || *type_filter == ACTOR_FIREOBJECT;

    // Virtual objects first: they belong to the map, so they are older than any unit a
    // script creates. KH and BFERF name a new vehicle after its call sign and then take
    // the first actor of that name as its parking spot.
    if (!type_filter || *type_filter == ACTOR_VIRTUAL) {
        for (std::size_t i = 0; i < s->num_virtual_objects(); ++i) {
            if (!s->virtual_object_alive(i) || (check_name && !bridge::equal_ci(s->virtual_object_name(i), name))) {
                continue;
            }
            out.push_back({bridge::kArea, static_cast<std::uint32_t>(i + 1)});
        }
    }
    if (!type_filter || *type_filter == ACTOR_SPAWNPOINT) {
        for (std::size_t i = 0; i < s->num_spawn_points(); ++i) {
            if (!s->spawn_point_alive(i) || (check_name && !bridge::equal_ci(s->spawn_point_name(i), name))) {
                continue;
            }
            out.push_back({bridge::kSpawn, static_cast<std::uint32_t>(i + 1)});
        }
    }
    if (want_objs) {
        const auto append = [&](std::uint32_t slot) {
            if (!want_kind || s->world().kind(slot) == *want_kind) {
                out.push_back({bridge::kObject, s->world().id(slot).value});
            }
        };
        if (check_name) {
            for (const auto slot : s->world().named_slots(name)) append(slot);
        } else {
            for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) append(slot);
        }
    }
    if (!type_filter || *type_filter == ACTOR_PATH) {
        const auto& paths = s->paths();
        for (std::size_t i = 0; i < paths.size(); ++i) {
            if (paths[i].removed || (check_name && !bridge::equal_ci(paths[i].name, name))) {
                continue;
            }
            out.push_back({bridge::kPath, static_cast<std::uint32_t>(i + 1)});
        }
    }
    if (!type_filter || *type_filter == ACTOR_TRIGGER) {
        for (std::size_t i = 0; i < s->num_triggers(); ++i) {
            if (check_name && !bridge::equal_ci(s->trigger_name(i), name)) continue;
            out.push_back({bridge::kTrigger, static_cast<std::uint32_t>(i + 1)});
        }
    }
    if (want_fires) {
        for (const sim::FireId fid : s->fire().map_fires()) {
            const auto info = s->fire().fire(fid);
            if (!info) {
                continue;
            }
            if (check_name && !bridge::equal_ci(info->name, name)) {
                continue;
            }
            out.push_back({bridge::kFire, fid.value});
        }
    }
    return out;
}

std::vector<bridge::HandleItem> collect_game_objects(std::optional<std::string_view> name_filter, bool prefix,
                                                     std::optional<sim::ObjectKind> kind_filter) {
    std::vector<bridge::HandleItem> out;
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return out;
    }
    if (name_filter && !prefix) {
        for (const auto slot : s->world().named_slots(*name_filter)) {
            if (!kind_filter || s->world().kind(slot) == *kind_filter) {
                out.push_back({bridge::kObject, s->world().id(slot).value});
            }
        }
        // Match GetGameObjects() order. Crew may share their vehicle's name
        // and scripts use index zero even after swap removal moved a crew member.
        std::ranges::sort(out, {}, &bridge::HandleItem::id);
        return out;
    }
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        if (kind_filter && s->world().kind(slot) != *kind_filter) continue;
        if (name_filter && !bridge::starts_with_ci(s->world().name(slot), *name_filter)) continue;
        out.push_back({bridge::kObject, s->world().id(slot).value});
    }
    return out;
}

std::vector<bridge::HandleItem> collect_fire_objects(const char* name_filter) {
    std::vector<bridge::HandleItem> out;
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return out;
    }
    const bool check_name = name_filter != nullptr;
    const std::string_view name = check_name ? std::string_view(name_filter) : std::string_view{};
    for (const sim::FireId fid : s->fire().map_fires()) {
        const auto info = s->fire().fire(fid);
        if (!info) {
            continue;
        }
        if (check_name && !bridge::equal_ci(info->name, name)) {
            continue;
        }
        out.push_back({bridge::kFire, fid.value});
    }
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        const sim::ObjectId oid = s->world().id(slot);
        const std::size_t n = s->fire().num_fire_children(oid);
        for (std::size_t i = 0; i < n; ++i) {
            const sim::FireId fid = s->fire().fire_child(oid, i);
            if (const auto info = s->fire().fire(fid);
                info && (!check_name || bridge::equal_ci(info->name, name))) {
                out.push_back({bridge::kFire, fid.value});
            }
        }
    }
    return out;
}

} // namespace

// --- SpawnPoint ----------------------------------------------------------------

SpawnPointList::SpawnPointList() = default;

SpawnPointList::SpawnPointList(const char* name) {
    if (name) std::tie(oe_list_id_, oe_list_gen_) = bridge::alloc_list(collect_actors(name, ACTOR_SPAWNPOINT));
}

SpawnPointList::~SpawnPointList() = default;

int SpawnPointList::GetNumSpawnPoints() const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    return items ? static_cast<int>(items->size()) : 0;
}

SpawnPoint* SpawnPointList::GetSpawnPoint(int index) const {
    // As with PathList, CINT can retain several borrowed pointers in a single call.
    static std::array<SpawnPoint, 1024> points;
    static std::size_t cursor = 0;
    SpawnPoint& point = points[cursor++ % points.size()];
    point = SpawnPoint{};
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    if (items && index >= 0 && static_cast<std::size_t>(index) < items->size()) {
        point.oe_kind_ = bridge::kSpawn;
        point.oe_id_ = (*items)[static_cast<std::size_t>(index)].id;
    }
    return &point;
}

SpawnPoint::SpawnPoint() = default;

SpawnPoint::SpawnPoint(const Actor* other) {
    if (!bridge::valid_ptr(other)) return;
    if (other->oe_kind_ == bridge::kSpawn) {
        oe_id_ = other->oe_id_;
        oe_kind_ = other->oe_kind_;
    } else if (bridge::as_path(*other)) {
        // A named ActorList can contain both the path and its emitter.
        // Accept either index only for an unambiguous same-name pair.
        const auto* s = bridge::simulation();
        const auto name = bridge::name_of(*other);
        if (name.empty()) return;
        const auto spawner = s->spawner_state(name);
        if (spawner && !bridge::equal_ci(spawner->path, name)) return;
        std::uint32_t match = 0;
        for (std::size_t i = 0; i < s->num_spawn_points(); ++i) {
            if (!s->spawn_point_alive(i) || !bridge::equal_ci(name, s->spawn_point_name(i))) continue;
            if (match) return;
            match = static_cast<std::uint32_t>(i + 1);
        }
        if (match) {
            oe_id_ = match;
            oe_kind_ = bridge::kSpawn;
        }
    }
}

SpawnPoint::~SpawnPoint() = default;

bool SpawnPoint::IsValid() const {
    return bridge::as_spawn(*this).has_value();
}

Vector SpawnPoint::GetPosition() const {
    return bridge::position_of(*this);
}

void SpawnPoint::GetPosition(float& x, float& y, float& z) {
    const Vector p = bridge::position_of(*this);
    x = p.x;
    y = p.y;
    z = p.z;
}

void SpawnPoint::SetEnabled(bool enabled) {
    sim::Simulation* s = bridge::simulation();
    const auto index = bridge::as_spawn(*this);
    if (s && index) {
        bridge::execute(sim::cmd::SetSpawnPointEnabled{std::string(s->spawn_point_name(*index)), enabled});
    }
}

// --- Actor -------------------------------------------------------------------

bool Actor::IsValid() const {
    return static_cast<bool>(bridge::as_object(*this)) || static_cast<bool>(bridge::as_fire(*this)) ||
           bridge::as_area(*this).has_value() || bridge::as_spawn(*this).has_value() ||
           bridge::as_path(*this).has_value() || bridge::as_trigger(*this).has_value();
}

int Actor::GetID() const {
    if (bridge::as_area(*this)) { // apart from object ids, so that no script takes it for one
        return static_cast<int>(bridge::kAreaIdBase + oe_id_);
    }
    if (bridge::as_spawn(*this)) {
        return static_cast<int>(bridge::kSpawnIdBase + oe_id_);
    }
    if (bridge::as_fire(*this)) {
        return static_cast<int>(bridge::kFireIdBase + oe_id_);
    }
    if (bridge::as_path(*this)) {
        return static_cast<int>(bridge::kPathIdBase + oe_id_);
    }
    if (bridge::as_trigger(*this)) {
        return static_cast<int>(bridge::kTriggerIdBase + oe_id_);
    }
    // Also of an object that is gone: scripts tidy up after a deleted unit by the id they noted in
    // the user data of its helpers (BFERF's DummyDirectionalLights takes the redirect signs away).
    return oe_kind_ == bridge::kObject || IsValid() ? static_cast<int>(oe_id_) : 0;
}

const char* Actor::GetName() {
    const std::string_view n = bridge::name_of(*this);
    return n.empty() ? "" : bridge::intern_name(n);
}

ActorType Actor::GetType() const {
    if (oe_kind_ == bridge::kGround) {
        return ACTOR_FLOOR; // a click on bare ground (script::ground_ref)
    }
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return ACTOR_UNKNOWN;
    }
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        const std::uint32_t slot = s->world().slot(oid);
        return slot != sim::World::kNoSlot ? bridge::actor_type_of(s->world().kind(slot)) : ACTOR_UNKNOWN;
    }
    if (bridge::as_fire(*this)) {
        return ACTOR_FIREOBJECT;
    }
    if (bridge::as_area(*this)) {
        return ACTOR_VIRTUAL;
    }
    if (bridge::as_spawn(*this)) {
        return ACTOR_SPAWNPOINT;
    }
    if (bridge::as_path(*this)) {
        return ACTOR_PATH;
    }
    if (bridge::as_trigger(*this)) {
        return ACTOR_TRIGGER;
    }
    return ACTOR_UNKNOWN;
}

Vector Actor::GetPosition() const {
    return bridge::position_of(*this);
}

void Actor::GetPosition(float& x, float& y, float& z) const {
    const Vector p = bridge::position_of(*this);
    x = p.x;
    y = p.y;
    z = p.z;
}

bool Actor::HasName(const char* name) {
    if (!IsValid() || !name) {
        return false;
    }
    return bridge::equal_ci(bridge::name_of(*this), name);
}

bool Actor::HasNamePrefix(const char* prefix) {
    if (!IsValid() || !prefix) {
        return false;
    }
    return bridge::starts_with_ci(bridge::name_of(*this), prefix);
}

void Actor::SetUserData(int data) {
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetUserData{oid, data});
    } else if (const auto entry = user_data_key(*this)) {
        const auto& [owner, key] = *entry;
        if (data == 0) {
            bridge::execute(sim::cmd::RemoveData{owner, key});
        } else {
            bridge::execute(sim::cmd::SetData{owner, key, sim::data_int(data)});
        }
    }
}

int Actor::GetUserData() const {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return 0;
    }
    if (const auto entry = user_data_key(*this)) {
        std::int32_t data = 0;
        s->world().data().get_int(entry->first, entry->second, data);
        return data;
    }
    const sim::ObjectId oid = bridge::as_object(*this);
    const std::uint32_t slot = oid ? s->world().slot(oid) : sim::World::kNoSlot;
    return slot != sim::World::kNoSlot ? s->world().user_data(slot) : 0;
}

float Actor::GetBoundingRadius() {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return 0.0f;
    }
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        const std::uint32_t slot = s->world().slot(oid);
        return slot != sim::World::kNoSlot ? s->world().radius(slot) : 0.0f;
    }
    if (const auto area = bridge::as_area(*this)) {
        return s->virtual_object_radius(*area);
    }
    return 0.0f;
}

float Actor::GetBoundingRadiusXY() {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return 0.0f;
    }
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        const std::uint32_t slot = s->world().slot(oid);
        return slot != sim::World::kNoSlot ? s->world().radius_xy(slot) : 0.0f;
    }
    if (const auto area = bridge::as_area(*this)) {
        return s->virtual_object_radius_xy(*area);
    }
    return 0.0f;
}

float Actor::GetBoundingRadiusDistXYToObject(Actor* other) {
    if (!IsValid() || !bridge::valid_ptr(other) || !other->IsValid()) {
        return 0.0f;
    }
    const Vector a = bridge::position_of(*this);
    const Vector b = bridge::position_of(*other);
    const float dist = std::hypot(b.x - a.x, b.y - a.y);
    return std::max(0.0f, dist - GetBoundingRadiusXY() - other->GetBoundingRadiusXY());
}

// --- GameObject identity & position ------------------------------------------

GameObject::GameObject() = default;

GameObject::GameObject(const Actor* other) {
    if (bridge::valid_ptr(other) && other->oe_kind_ == bridge::kObject) {
        oe_id_ = other->oe_id_;
        oe_kind_ = other->oe_kind_;
    }
}

GameObject::~GameObject() = default;

bool GameObject::IsValid() const {
    return static_cast<bool>(bridge::as_object(*this));
}

GameObjectType GameObject::GetObjectType() const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    if (!s || !oid) {
        return TYPE_UNKNOWN;
    }
    const std::uint32_t slot = s->world().slot(oid);
    return slot != sim::World::kNoSlot ? bridge::object_type_of(s->world().kind(slot)) : TYPE_UNKNOWN;
}

Vector GameObject::GetPosition() const {
    return bridge::position_of(*this);
}

GameObjectList GameObject::GetObjectsInRange(float range, int actor_types) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId caller_id = bridge::as_object(*this);
    if (!s || !caller_id || !(range >= 0.0f)) {
        return {};
    }
    const std::uint32_t caller_slot = s->world().slot(caller_id);
    if (caller_slot == sim::World::kNoSlot) {
        return {};
    }
    const Vec3 origin = s->world().position(caller_slot);
    const float max_dist_sq = range * range;
    const auto type_mask = static_cast<std::uint32_t>(actor_types);

    struct Entry {
        float dist_sq;
        std::uint32_t id;
    };
    std::vector<Entry> matches;
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        // **likely**: hidden vehicles and things are not found, hidden persons are. AUBMP shows its
        // crash cars one at a time and checks that the space around each is free of vehicles: the
        // hidden ones must not count. BFERF finds the hidden person that holds a supply hose at its
        // vehicle or distributor this way; without it the hose could never be taken off again.
        if (slot == caller_slot ||
            ((s->world().flags(slot) & sim::kHidden) && s->world().kind(slot) != sim::ObjectKind::Person)) {
            continue;
        }
        const auto type_bit = static_cast<std::uint32_t>(bridge::actor_type_of(s->world().kind(slot)));
        if ((type_mask & type_bit) == 0) {
            continue;
        }
        const float dist_sq = sim::distance_sq_xy(origin, s->world().position(slot));
        if (dist_sq <= max_dist_sq) {
            matches.push_back({dist_sq, s->world().id(slot).value});
        }
    }
    std::stable_sort(matches.begin(), matches.end(),
                     [](const Entry& a, const Entry& b) { return a.dist_sq < b.dist_sq; });

    std::vector<bridge::HandleItem> items;
    items.reserve(matches.size());
    for (const Entry& m : matches) {
        items.push_back({bridge::kObject, m.id});
    }
    GameObjectList out;
    std::tie(out.oe_list_id_, out.oe_list_gen_) = bridge::alloc_list(std::move(items));
    return out;
}

// --- Lists -------------------------------------------------------------------

ActorList::ActorList() = default;

ActorList::ActorList(const char* name) {
    if (name) {
        std::tie(oe_list_id_, oe_list_gen_) = bridge::alloc_list(collect_actors(name, std::nullopt));
    }
}

ActorList::ActorList(ActorType type) {
    std::tie(oe_list_id_, oe_list_gen_) = bridge::alloc_list(collect_actors(nullptr, type));
}

ActorList::~ActorList() = default;

int ActorList::GetNumActors() const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    return items ? static_cast<int>(items->size()) : 0;
}

Actor* ActorList::GetActor(int index) const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    if (!items || index < 0 || static_cast<std::size_t>(index) >= items->size()) {
        return bridge::borrow_actor(bridge::kNone, 0);
    }
    const auto item = (*items)[static_cast<std::size_t>(index)];
    return bridge::borrow_actor(item.kind, item.id);
}

GameObjectList::GameObjectList() = default;

GameObjectList::GameObjectList(const char* name) {
    if (name) {
        std::tie(oe_list_id_, oe_list_gen_) =
            bridge::alloc_list(collect_game_objects(std::string_view(name), false, std::nullopt));
    }
}

GameObjectList::~GameObjectList() = default;

int GameObjectList::GetNumObjects() const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    return items ? static_cast<int>(items->size()) : 0;
}

GameObject* GameObjectList::GetObject(int index) const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    if (!items || index < 0 || static_cast<std::size_t>(index) >= items->size()) {
        return bridge::borrow_game_object(sim::kNoObject);
    }
    const auto item = (*items)[static_cast<std::size_t>(index)];
    return bridge::borrow_game_object(item.kind == bridge::kObject ? sim::ObjectId{item.id} : sim::kNoObject);
}

int GameObjectList::GetNumBurningObjects() const {
    sim::Simulation* s = bridge::simulation();
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    if (!s || !items) {
        return 0;
    }
    int n = 0;
    for (const auto& item : *items) {
        if (item.kind == bridge::kObject && s->fire().is_burning(sim::ObjectId{item.id})) {
            ++n;
        }
    }
    return n;
}

FireObjectList::FireObjectList() = default;

FireObjectList::FireObjectList(const char* name) {
    if (name) {
        std::tie(oe_list_id_, oe_list_gen_) = bridge::alloc_list(collect_fire_objects(name));
    }
}

FireObjectList::~FireObjectList() = default;

int FireObjectList::GetNumFireObjects() const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    return items ? static_cast<int>(items->size()) : 0;
}

FireObject* FireObjectList::GetFireObject(int index) const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    if (!items || index < 0 || static_cast<std::size_t>(index) >= items->size()) {
        return bridge::borrow_fire_object(sim::kNoFire);
    }
    const auto item = (*items)[static_cast<std::size_t>(index)];
    return bridge::borrow_fire_object(item.kind == bridge::kFire ? sim::FireId{item.id} : sim::kNoFire);
}

// --- Game lookups ------------------------------------------------------------

namespace Game {

ActorList GetActors() {
    ActorList l;
    std::tie(l.oe_list_id_, l.oe_list_gen_) = bridge::alloc_list(collect_actors(nullptr, std::nullopt));
    return l;
}

ActorList GetActors(const char* name) {
    return ActorList(name);
}

ActorList GetActors(ActorType type) {
    return ActorList(type);
}

GameObjectList GetGameObjects() {
    GameObjectList l;
    auto objects = collect_game_objects(std::nullopt, false, std::nullopt);
    // Mission setup can bind a vehicle and board its later-created crew in
    // one pass. Map storage order (and swap removal) need not follow IDs.
    std::ranges::sort(objects, {}, &bridge::HandleItem::id);
    std::tie(l.oe_list_id_, l.oe_list_gen_) = bridge::alloc_list(std::move(objects));
    return l;
}

GameObjectList GetGameObjects(const char* name) {
    return GameObjectList(name);
}

GameObjectList GetGameObjects(GameObjectType type) {
    GameObjectList l;
    const auto kind = bridge::kind_from_object_type(type);
    if (kind) {
        std::tie(l.oe_list_id_, l.oe_list_gen_) =
            bridge::alloc_list(collect_game_objects(std::nullopt, false, kind));
    }
    return l;
}

GameObjectList GetGameObjectsWithPrefix(const char* prefix) {
    GameObjectList l;
    if (prefix) {
        std::tie(l.oe_list_id_, l.oe_list_gen_) =
            bridge::alloc_list(collect_game_objects(std::string_view(prefix), true, std::nullopt));
    }
    return l;
}

} // namespace Game

} // namespace oe::legacy_api
