#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "oe/script/legacy_dispatch.hpp"

#include <algorithm>
#include <array>

namespace oe::script::detail {
namespace {
sim::Simulation* g_sim = nullptr;
}
} // namespace oe::script::detail

namespace oe::legacy_api::bridge {
namespace {

constexpr std::size_t kListRingSize = 4096;
constexpr std::size_t kBorrowRingSize = 1024;
constexpr std::size_t kNameRingSize = 512;

struct ListSlot {
    std::uint32_t gen = 0;
    std::vector<HandleItem> items;
};

struct BridgeState {
    std::array<ListSlot, kListRingSize> lists{};
    std::array<std::uint32_t, kListRingSize> protected_lists{};
    std::uint32_t list_cursor = 0;
    std::uint32_t next_gen = 1;

    std::array<Actor, kBorrowRingSize> actors{};
    std::size_t actor_cursor = 0;
    std::array<GameObject, kBorrowRingSize> game_objects{};
    std::size_t game_cursor = 0;
    // A single CheckPossible can walk thousands of GetObject results.
    // These must never overwrite that call's Caller and Target.
    std::array<GameObject, kBorrowRingSize> arguments{};
    std::size_t argument_cursor = 0;
    std::array<FireObject, kBorrowRingSize> fire_objects{};
    std::size_t fire_cursor = 0;
    std::array<Person, kBorrowRingSize> persons{};
    std::size_t person_cursor = 0;
    std::array<Vehicle, kBorrowRingSize> vehicles{};
    std::size_t vehicle_cursor = 0;

    oe::Vec3 command_pos;
    bool priority_key = false;
    std::optional<std::uint8_t> order_input;
    sim::ObjectId order_unit;

    std::array<std::string, kNameRingSize> names{};
    std::size_t name_cursor = 0;
};

BridgeState& state() {
    static BridgeState s;
    return s;
}

char lower_ascii(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

} // namespace

sim::Simulation* simulation() {
    return oe::script::detail::g_sim;
}

bool valid_ptr(const void* p) {
    return reinterpret_cast<std::uintptr_t>(p) >= 4096;
}

sim::ObjectId as_object(const Actor& a) {
    sim::Simulation* s = simulation();
    if (!s || a.oe_kind_ != kObject || a.oe_id_ == 0) {
        return sim::kNoObject;
    }
    const sim::ObjectId id{a.oe_id_};
    return s->world().exists(id) ? id : sim::kNoObject;
}

sim::FireId as_fire(const Actor& a) {
    sim::Simulation* s = simulation();
    if (!s || a.oe_kind_ != kFire || a.oe_id_ == 0) {
        return sim::kNoFire;
    }
    const sim::FireId id{a.oe_id_};
    return s->fire().fire(id).has_value() ? id : sim::kNoFire;
}

bool is_kind(const Actor& a, sim::ObjectKind expected) {
    sim::Simulation* s = simulation();
    const sim::ObjectId id = as_object(a);
    if (!s || !id) {
        return false;
    }
    const std::uint32_t slot = s->world().slot(id);
    return slot != sim::World::kNoSlot && s->world().kind(slot) == expected;
}

bool is_other_kind(const Actor& a, sim::ObjectKind expected) {
    sim::Simulation* s = simulation();
    const sim::ObjectId id = as_object(a);
    const std::uint32_t slot = s && id ? s->world().slot(id) : sim::World::kNoSlot;
    return slot != sim::World::kNoSlot && s->world().kind(slot) != expected;
}

Vector vec_to_legacy(oe::Vec3 v) {
    Vector out;
    out.x = v.x;
    out.y = v.y;
    out.z = v.z;
    return out;
}

oe::Vec3 vec_from_legacy(const Vector& v) {
    return {v.x, v.y, v.z};
}

sim::ActionInsert insert_mode(ActionInsertMode m) {
    switch (m) {
    case ACTION_INSERT: return sim::ActionInsert::Insert;
    case ACTION_INSERTAFTERFIRST: return sim::ActionInsert::InsertAfterFirst;
    case ACTION_INSERTBEFORELAST: return sim::ActionInsert::InsertBeforeLast;
    case ACTION_NEWLIST: return sim::ActionInsert::NewList;
    case ACTION_REPLACEFIRST: return sim::ActionInsert::ReplaceFirst;
    case ACTION_APPEND: return sim::ActionInsert::Append;
    default: return static_cast<sim::ActionInsert>(0xff); // unrecognised modes never enqueue
    }
}

bool equal_ci(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower_ascii(x) == lower_ascii(y); });
}

bool starts_with_ci(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && equal_ci(s.substr(0, prefix.size()), prefix);
}

ActorType actor_type_of(sim::ObjectKind k) {
    switch (k) {
    case sim::ObjectKind::Object: return ACTOR_OBJECT;
    case sim::ObjectKind::House: return ACTOR_HOUSE;
    case sim::ObjectKind::OpenHouse: return ACTOR_OPEN_HOUSE;
    case sim::ObjectKind::Vehicle: return ACTOR_VEHICLE;
    case sim::ObjectKind::Person: return ACTOR_PERSON;
    }
    return ACTOR_UNKNOWN;
}

GameObjectType object_type_of(sim::ObjectKind k) {
    switch (k) {
    case sim::ObjectKind::Object: return TYPE_OBJECT;
    case sim::ObjectKind::House: return TYPE_HOUSE;
    case sim::ObjectKind::OpenHouse: return TYPE_OPEN_HOUSE;
    case sim::ObjectKind::Vehicle: return TYPE_VEHICLE;
    case sim::ObjectKind::Person: return TYPE_PERSON;
    }
    return TYPE_UNKNOWN;
}

std::optional<sim::ObjectKind> kind_from_actor_type(ActorType t) {
    switch (t) {
    case ACTOR_OBJECT: return sim::ObjectKind::Object;
    case ACTOR_HOUSE: return sim::ObjectKind::House;
    case ACTOR_OPEN_HOUSE: return sim::ObjectKind::OpenHouse;
    case ACTOR_VEHICLE: return sim::ObjectKind::Vehicle;
    case ACTOR_PERSON: return sim::ObjectKind::Person;
    default: return std::nullopt;
    }
}

std::optional<sim::ObjectKind> kind_from_object_type(GameObjectType t) {
    switch (t) {
    case TYPE_OBJECT: return sim::ObjectKind::Object;
    case TYPE_HOUSE: return sim::ObjectKind::House;
    case TYPE_OPEN_HOUSE: return sim::ObjectKind::OpenHouse;
    case TYPE_VEHICLE: return sim::ObjectKind::Vehicle;
    case TYPE_PERSON: return sim::ObjectKind::Person;
    default: return std::nullopt;
    }
}

std::optional<std::size_t> as_area(const Actor& a) {
    sim::Simulation* s = simulation();
    if (!s || a.oe_kind_ != kArea || a.oe_id_ == 0 || !s->virtual_object_alive(a.oe_id_ - 1)) {
        return std::nullopt;
    }
    return a.oe_id_ - 1;
}

std::optional<std::size_t> as_spawn(const Actor& a) {
    sim::Simulation* s = simulation();
    if (!s || a.oe_kind_ != kSpawn || a.oe_id_ == 0 || !s->spawn_point_alive(a.oe_id_ - 1)) {
        return std::nullopt;
    }
    return a.oe_id_ - 1;
}

std::optional<std::size_t> as_trigger(const Actor& a) {
    sim::Simulation* s = simulation();
    if (!s || a.oe_kind_ != kTrigger || a.oe_id_ == 0 || a.oe_id_ > s->num_triggers()) {
        return std::nullopt;
    }
    return a.oe_id_ - 1;
}

std::optional<std::size_t> as_path(const Actor& a) {
    sim::Simulation* s = simulation();
    if (!s || a.oe_kind_ != kPath || a.oe_id_ == 0 || a.oe_id_ > s->paths().size() || s->paths()[a.oe_id_ - 1].removed) {
        return std::nullopt;
    }
    return a.oe_id_ - 1;
}

Vector position_of(const Actor& a) {
    sim::Simulation* s = simulation();
    if (!s) {
        return {};
    }
    if (const sim::ObjectId id = as_object(a)) {
        const std::uint32_t slot = s->world().slot(id);
        if (slot != sim::World::kNoSlot && (s->world().flags(slot) & sim::kUnplaced)) {
            const auto* mover = s->world().mover(id);
            if (!mover || !mover->staged_in_building) return Vector(-65500.0f, 65500.0f, -65500.0f);
        }
        return slot != sim::World::kNoSlot ? vec_to_legacy(s->world().position(slot)) : Vector{};
    }
    if (const sim::FireId fid = as_fire(a)) {
        if (const auto info = s->fire().fire(fid)) {
            return vec_to_legacy(info->position);
        }
    }
    if (const auto area = as_area(a)) {
        return vec_to_legacy(s->virtual_object_position(*area));
    }
    if (const auto sp = as_spawn(a)) {
        return vec_to_legacy(s->spawn_point_position(*sp));
    }
    if (const auto trigger = as_trigger(a)) {
        return vec_to_legacy(s->trigger_position(*trigger));
    }
    if (as_path(a)) {
        return Path(&a).GetStartPosition();
    }
    return {};
}

std::string_view area_query_name(const sim::Simulation& sim, std::string_view name) {
    constexpr std::string_view space = " \t\r\n";
    if (name.empty() || (space.find(name.front()) == space.npos && space.find(name.back()) == space.npos) ||
        sim.has_virtual_object(name)) return name;
    const auto first = name.find_first_not_of(space);
    if (first == name.npos) return name;
    return name.substr(first, name.find_last_not_of(space) - first + 1);
}

std::string_view name_of(const Actor& a) {
    sim::Simulation* s = simulation();
    if (!s) {
        return {};
    }
    if (const sim::ObjectId id = as_object(a)) {
        const std::uint32_t slot = s->world().slot(id);
        return slot != sim::World::kNoSlot ? std::string_view(s->world().name(slot)) : std::string_view{};
    }
    if (const sim::FireId fid = as_fire(a)) {
        if (const auto info = s->fire().fire(fid)) {
            return intern_name(info->name);
        }
    }
    if (const auto area = as_area(a)) {
        return s->virtual_object_name(*area);
    }
    if (const auto sp = as_spawn(a)) {
        return s->spawn_point_name(*sp);
    }
    if (const auto trigger = as_trigger(a)) {
        return s->trigger_name(*trigger);
    }
    if (const auto path = as_path(a)) {
        return s->paths()[*path].name;
    }
    return {};
}

FireObject make_fire_object(sim::FireId id) {
    FireObject out;
    if (id) {
        out.oe_id_ = id.value;
        out.oe_kind_ = kFire;
    }
    return out;
}

std::pair<std::uint32_t, std::uint32_t> alloc_list(std::vector<HandleItem> items) {
    BridgeState& st = state();
    // A mod can cache e.g. its alarm panels for the entire session.
    // Once per lap, skip snapshots still referenced by script globals.
    for (std::size_t skipped = 0;; ++skipped) {
        if (st.list_cursor == kListRingSize) {
            st.protected_lists.fill(0);
            script::detail::mark_global_lists(st.protected_lists);
            st.list_cursor = 0;
        }
        const auto pinned = st.protected_lists[st.list_cursor];
        if (!pinned || pinned != st.lists[st.list_cursor].gen) break;
        if (skipped == kListRingSize) return {};
        ++st.list_cursor;
    }
    const std::uint32_t idx = st.list_cursor++;
    const std::uint32_t gen = st.next_gen++;
    if (st.next_gen == 0) {
        st.next_gen = 1;
    }
    st.lists[idx].gen = gen;
    st.lists[idx].items = std::move(items);
    return {idx + 1, gen};
}

const std::vector<HandleItem>* read_list(std::uint32_t id, std::uint32_t gen) {
    if (!simulation() || id == 0 || id > kListRingSize || gen == 0) {
        return nullptr;
    }
    const ListSlot& slot = state().lists[id - 1];
    return slot.gen == gen ? &slot.items : nullptr;
}

Actor* borrow_actor(std::uint32_t kind, std::uint32_t id) {
    BridgeState& st = state();
    Actor& slot = st.actors[st.actor_cursor++ % kBorrowRingSize];
    slot = Actor{};
    slot.oe_kind_ = kind;
    slot.oe_id_ = id;
    return &slot;
}

GameObject* borrow_game_object(sim::ObjectId id) {
    BridgeState& st = state();
    GameObject& slot = st.game_objects[st.game_cursor++ % kBorrowRingSize];
    slot = GameObject{};
    if (id) {
        slot.oe_kind_ = kObject;
        slot.oe_id_ = id.value;
    }
    return &slot;
}

Person* borrow_person(sim::ObjectId id) {
    BridgeState& st = state();
    Person& slot = st.persons[st.person_cursor++ % kBorrowRingSize];
    slot = Person{};
    if (id) {
        slot.oe_kind_ = kObject;
        slot.oe_id_ = id.value;
    }
    return &slot;
}

Vehicle* borrow_vehicle(sim::ObjectId id) {
    BridgeState& st = state();
    Vehicle& slot = st.vehicles[st.vehicle_cursor++ % kBorrowRingSize];
    slot = Vehicle{};
    if (id) {
        slot.oe_kind_ = kObject;
        slot.oe_id_ = id.value;
    }
    return &slot;
}

sim::WeatherControls& legacy_weather() {
    return script::detail::presentation()->weather;
}

std::unordered_map<std::uint32_t, int>& placement() {
    static std::unordered_map<std::uint32_t, int> values;
    return values;
}

std::unordered_map<std::uint32_t, bool>& parking() {
    static std::unordered_map<std::uint32_t, bool> values;
    return values;
}

oe::Vec3 command_pos() {
    return state().command_pos;
}

sim::ObjectId order_unit() {
    return state().order_unit;
}

bool priority_key() {
    return state().priority_key;
}

bool input_held(std::uint8_t mask) {
    // A synchronous order can arrive before this tick's queued input changes.
    if (const auto bits = state().order_input) return (*bits & mask) != 0;
    const auto* s = simulation();
    return s && (s->held_input() & mask) != 0;
}

std::atomic<bool>& left_shift() {
    static std::atomic<bool> held{false};
    return held;
}

std::atomic<bool>& right_shift() {
    static std::atomic<bool> held{false};
    return held;
}

std::atomic<bool>& left_ctrl() {
    static std::atomic<bool> held{false};
    return held;
}

std::atomic<bool>& right_ctrl() {
    static std::atomic<bool> held{false};
    return held;
}

FireObject* borrow_fire_object(sim::FireId id) {
    BridgeState& st = state();
    FireObject& slot = st.fire_objects[st.fire_cursor++ % kBorrowRingSize];
    slot = FireObject{};
    if (id) {
        slot.oe_kind_ = kFire;
        slot.oe_id_ = id.value;
    }
    return &slot;
}

const char* intern_name(std::string_view name) {
    if (name.empty()) {
        return "";
    }
    BridgeState& st = state();
    std::string& slot = st.names[st.name_cursor++ % kNameRingSize];
    slot.assign(name.data(), name.size());
    return slot.c_str();
}

} // namespace oe::legacy_api::bridge

namespace oe::script::detail {

void set_bridge_simulation(sim::Simulation* sim, bool keep_dialogs) {
    if (!keep_dialogs) reset_dialogs(); // remove panels from the previous simulation while still bound
    g_sim = sim;
    auto& st = oe::legacy_api::bridge::state();
    for (auto& slot : st.lists) {
        slot.gen = 0;
        slot.items.clear();
    }
    st.order_input.reset();
    st.list_cursor = 0;
    st.protected_lists.fill(0);
    st.actor_cursor = 0;
    st.game_cursor = 0;
    st.fire_cursor = 0;
    st.person_cursor = 0;
    st.vehicle_cursor = 0;
    legacy_api::bridge::parking().clear();
    legacy_api::bridge::placement().clear();
}

sim::Simulation* bridge_simulation() {
    return g_sim;
}

} // namespace oe::script::detail

namespace oe::script {

void set_command_position(Vec3 position) {
    legacy_api::bridge::state().command_pos = position;
}

void set_priority_key(bool pressed) {
    legacy_api::bridge::state().priority_key = pressed;
}

void set_order_unit(sim::ObjectId unit) {
    legacy_api::bridge::state().order_unit = unit;
}

void set_order_input(std::optional<std::uint8_t> bits) {
    legacy_api::bridge::state().order_input = bits;
}

void set_left_shift(bool pressed) {
    legacy_api::bridge::left_shift().store(pressed, std::memory_order_relaxed);
}

void set_right_shift(bool pressed) {
    legacy_api::bridge::right_shift().store(pressed, std::memory_order_relaxed);
}

void set_left_ctrl(bool pressed) {
    legacy_api::bridge::left_ctrl().store(pressed, std::memory_order_relaxed);
}

void set_right_ctrl(bool pressed) {
    legacy_api::bridge::right_ctrl().store(pressed, std::memory_order_relaxed);
}

ObjectRef game_object_ref(sim::ObjectId id) {
    auto& st = legacy_api::bridge::state();
    auto& slot = st.arguments[st.argument_cursor++ % st.arguments.size()];
    slot = legacy_api::GameObject{};
    if (id) {
        slot.oe_kind_ = legacy_api::bridge::kObject;
        slot.oe_id_ = id.value;
    }
    return ObjectRef{"GameObject", &slot};
}

ObjectRef ground_ref() {
    auto* ground = static_cast<legacy_api::GameObject*>(game_object_ref(sim::kNoObject).address);
    ground->oe_kind_ = legacy_api::bridge::kGround;
    return ObjectRef{"GameObject", ground};
}

} // namespace oe::script
