// OpenHouse, OpenHouseList and Person house queries/actions
// (docs/legacy/scripts.md, "Engine functions to implement first", chain 1;
// docs/formats/e4p.md, "Unit data").
#include "api/bridge.hpp"

#include "legacy_api.hpp"
#include "oe/sim/vec.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace oe::legacy_api {
namespace {

using sim::operator+;
using sim::operator*;

constexpr float kDoorGap = 60.0f; // likely: matches units.cpp kDoorGap
constexpr std::size_t kHouseBorrowRingSize = 256;

struct HouseKey {
    const sim::Simulation* sim = nullptr;
    sim::ObjectId id;

    bool operator==(const HouseKey&) const = default;
};

struct HouseKeyHash {
    std::size_t operator()(const HouseKey& k) const noexcept {
        const auto a = reinterpret_cast<std::uintptr_t>(k.sim);
        return std::hash<std::uintptr_t>{}(a) ^ (std::hash<std::uint32_t>{}(k.id.value) << 1);
    }
};

struct HouseState {
    bool ceiling_open = false;
    std::unordered_set<int> open_doors;
    std::unordered_set<int> locked_doors;
};

std::unordered_map<HouseKey, HouseState, HouseKeyHash>& house_states() {
    static std::unordered_map<HouseKey, HouseState, HouseKeyHash> states;
    return states;
}

OpenHouse* borrow_open_house(sim::ObjectId id) {
    static std::array<OpenHouse, kHouseBorrowRingSize> ring{};
    static std::size_t cursor = 0;
    OpenHouse& slot = ring[cursor];
    cursor = (cursor + 1) % ring.size();
    slot = OpenHouse();
    if (id) {
        slot.oe_id_ = id.value;
        slot.oe_kind_ = bridge::kObject;
    }
    return &slot;
}

sim::Simulation* bound_house(const Actor& a, sim::ObjectId& id) {
    sim::Simulation* s = bridge::simulation();
    id = bridge::as_object(a);
    if (!s || !id) {
        return nullptr;
    }
    const std::uint32_t slot = s->world().slot(id);
    if (slot == sim::World::kNoSlot || s->world().kind(slot) != sim::ObjectKind::OpenHouse) {
        return nullptr;
    }
    return s;
}

sim::Simulation* bound_person(const Actor& a, sim::ObjectId& id) {
    sim::Simulation* s = bridge::simulation();
    id = bridge::as_object(a);
    if (!s || !id) {
        return nullptr;
    }
    const std::uint32_t slot = s->world().slot(id);
    if (slot == sim::World::kNoSlot || s->world().kind(slot) != sim::ObjectKind::Person) {
        return nullptr;
    }
    return s;
}

// Likely: 1-based index into model::UnitPrototype::doors (0 means no entrance door,
// because model::UnitDoor does not store legacy .e4p child IDs).
int entrance_door_id(const sim::Simulation& s, sim::ObjectId house_id) {
    const model::UnitPrototype* u = s.unit(house_id);
    if (!u) {
        return 0;
    }
    for (std::size_t i = 0; i < u->doors.size(); ++i) {
        if (u->doors[i].entrance) {
            return static_cast<int>(i + 1);
        }
    }
    return 0;
}

bool has_door(const sim::Simulation& s, sim::ObjectId house_id, int door_id) {
    const model::UnitPrototype* u = s.unit(house_id);
    return u && door_id >= 1 && static_cast<std::size_t>(door_id) <= u->doors.size();
}

Vec3 rotate_vec(const Mat3& r, Vec3 v) {
    return {r.m[0][0] * v.x + r.m[0][1] * v.y + r.m[0][2] * v.z,
            r.m[1][0] * v.x + r.m[1][1] * v.y + r.m[1][2] * v.z,
            r.m[2][0] * v.x + r.m[2][1] * v.y + r.m[2][2] * v.z};
}

Vector door_position(const sim::Simulation& s, sim::ObjectId house_id, int door_id, bool front,
                     float offset) {
    const model::UnitPrototype* u = s.unit(house_id);
    const std::uint32_t slot = s.world().slot(house_id);
    if (!u || slot == sim::World::kNoSlot || door_id < 1 ||
        static_cast<std::size_t>(door_id) > u->doors.size()) {
        return {};
    }
    const model::UnitDoor& d = u->doors[static_cast<std::size_t>(door_id - 1)];
    const Mat3& r = s.world().rotation(slot);
    const Vec3 origin = s.world().position(slot);

    Vec3 out{d.position.x, d.position.y, 0.0f};
    if (const float len = sim::length_xy(out); len > 1.0f) {
        out = out * (1.0f / len);
    } else {
        out = {1.0f, 0.0f, 0.0f};
    }

    // Likely: front = outside (+gap), back = inside (-gap); positive offset overrides default gap.
    const float gap = offset > 0.0f ? offset : kDoorGap;
    const float sign = front ? 1.0f : -1.0f;
    Vec3 p = origin + rotate_vec(r, d.position) + rotate_vec(r, out) * (sign * gap);
    p.z = s.ground_height(p.x, p.y);
    return bridge::vec_to_legacy(p);
}

bool is_squad_person(const sim::Simulation& s, sim::ObjectId id) {
    const sim::PersonState* ps = s.persons().find(id);
    if (ps) {
        return ps->role == sim::PersonRole::Squad;
    }
    const model::UnitPrototype* u = s.unit(id);
    return u && u->person && u->person->role == static_cast<std::int32_t>(sim::PersonRole::Squad);
}

std::vector<bridge::HandleItem> collect_persons_inside(const sim::Simulation& s, sim::ObjectId house_id,
                                                       bool want_squad) {
    std::vector<bridge::HandleItem> out;
    for (const sim::Mover& m : s.world().movers()) {
        if (m.house != house_id || m.vehicle) {
            continue;
        }
        const std::uint32_t slot = s.world().slot(m.id);
        if (slot == sim::World::kNoSlot || s.world().kind(slot) != sim::ObjectKind::Person) {
            continue;
        }
        if (is_squad_person(s, m.id) == want_squad) {
            out.push_back({bridge::kObject, m.id.value});
        }
    }
    return out;
}

std::vector<bridge::HandleItem> collect_open_houses(const char* name_filter) {
    std::vector<bridge::HandleItem> out;
    sim::Simulation* s = bridge::simulation();
    if (!s || !name_filter) {
        return out;
    }
    const std::string_view name(name_filter);
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        if (s->world().kind(slot) == sim::ObjectKind::OpenHouse &&
            bridge::equal_ci(s->world().name(slot), name)) {
            out.push_back({bridge::kObject, s->world().id(slot).value});
        }
    }
    return out;
}

} // namespace

// --- OpenHouse ---------------------------------------------------------------

int OpenHouse::GetEntranceDoorID() const {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    return s ? entrance_door_id(*s, id) : 0;
}

bool OpenHouse::IsDoor(int door_id) const {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    return s && has_door(*s, id, door_id);
}

bool OpenHouse::HasGroundEntrance() const {
    return GetEntranceDoorID() != 0;
}

Vector OpenHouse::GetDoorPosition(int door_id, bool front) const {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    return s ? door_position(*s, id, door_id, front, 0.0f) : Vector{};
}

void OpenHouse::GetDoorPosition(int door_id, bool front, float& x, float& y, float& z) const {
    const Vector v = GetDoorPosition(door_id, front);
    x = v.x;
    y = v.y;
    z = v.z;
}

Vector OpenHouse::GetEntrancePosition(bool front, float offset) const {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    if (!s) {
        return {};
    }
    const int door_id = entrance_door_id(*s, id);
    return door_position(*s, id, door_id, front, offset);
}

void OpenHouse::GetEntrancePosition(bool front, float& x, float& y, float& z) const {
    const Vector v = GetEntrancePosition(front, 0.0f);
    x = v.x;
    y = v.y;
    z = v.z;
}

bool OpenHouse::IsOpen() const {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    if (!s) {
        return false;
    }
    const auto it = house_states().find({s, id});
    if (it == house_states().end()) {
        return false;
    }
    const int eid = entrance_door_id(*s, id);
    if (eid != 0) {
        return it->second.open_doors.contains(eid);
    }
    return !it->second.open_doors.empty();
}

bool OpenHouse::IsLocked() const {
    const int eid = GetEntranceDoorID();
    return eid != 0 && IsDoorLocked(eid);
}

bool OpenHouse::IsDoorLocked(int door_id) const {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    if (!s || !has_door(*s, id, door_id)) {
        return false;
    }
    const auto it = house_states().find({s, id});
    return it != house_states().end() && it->second.locked_doors.contains(door_id);
}

void OpenHouse::OpenDoor(int door_id) {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    if (!s || !has_door(*s, id, door_id)) {
        return;
    }
    // Likely: stored in script bridge state until sim::World carries per-house door state.
    HouseState& st = house_states()[{s, id}];
    st.open_doors.insert(door_id);
    st.locked_doors.erase(door_id);
}

bool OpenHouse::IsCeilingOpen() const {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    if (!s) {
        return false;
    }
    const auto it = house_states().find({s, id});
    return it != house_states().end() && it->second.ceiling_open;
}

void OpenHouse::ShowCeiling(bool show, bool, bool) const {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    if (!s) {
        return;
    }
    // Likely: ShowCeiling(false) hides/opens the ceiling; ShowCeiling(true) closes it.
    house_states()[{s, id}].ceiling_open = !show;
}

int OpenHouse::NumSquadPersonsInside() const {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    return s ? static_cast<int>(collect_persons_inside(*s, id, true).size()) : 0;
}

int OpenHouse::NumNonSquadPersonsInside() const {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    return s ? static_cast<int>(collect_persons_inside(*s, id, false).size()) : 0;
}

PersonList OpenHouse::GetSquadPersonsInside() {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    PersonList out;
    if (s) {
        std::tie(out.oe_list_id_, out.oe_list_gen_) =
            bridge::alloc_list(collect_persons_inside(*s, id, true));
    }
    return out;
}

PersonList OpenHouse::GetNonSquadPersonsInside() {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    PersonList out;
    if (s) {
        std::tie(out.oe_list_id_, out.oe_list_gen_) =
            bridge::alloc_list(collect_persons_inside(*s, id, false));
    }
    return out;
}

// --- OpenHouseList -----------------------------------------------------------

OpenHouseList::OpenHouseList() = default;

OpenHouseList::OpenHouseList(const char* name) {
    if (name) {
        std::tie(oe_list_id_, oe_list_gen_) = bridge::alloc_list(collect_open_houses(name));
    }
}

OpenHouseList::~OpenHouseList() = default;

int OpenHouseList::GetNumOpenHouses() const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    return items ? static_cast<int>(items->size()) : 0;
}

OpenHouse* OpenHouseList::GetOpenHouse(int index) const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    if (!items || index < 0 || static_cast<std::size_t>(index) >= items->size()) {
        return borrow_open_house(sim::kNoObject);
    }
    const auto item = (*items)[static_cast<std::size_t>(index)];
    return borrow_open_house(item.kind == bridge::kObject ? sim::ObjectId{item.id} : sim::kNoObject);
}

// --- Person ------------------------------------------------------------------

bool Person::IsInHouseWithGroundEntrance() const {
    sim::ObjectId id;
    sim::Simulation* s = bound_person(*this, id);
    if (!s) {
        return false;
    }
    const sim::Mover* m = s->world().mover(id);
    if (!m || !m->house) {
        return false;
    }
    const std::uint32_t hslot = s->world().slot(m->house);
    if (hslot == sim::World::kNoSlot || s->world().kind(hslot) != sim::ObjectKind::OpenHouse) {
        return false;
    }
    return entrance_door_id(*s, m->house) != 0;
}

Vector Person::GetEnteredHouseEntrancePosition(bool front) const {
    sim::ObjectId id;
    sim::Simulation* s = bound_person(*this, id);
    if (!s) {
        return {};
    }
    const sim::Mover* m = s->world().mover(id);
    if (!m || !m->house) {
        return {};
    }
    const std::uint32_t hslot = s->world().slot(m->house);
    if (hslot == sim::World::kNoSlot || s->world().kind(hslot) != sim::ObjectKind::OpenHouse) {
        return {};
    }
    return door_position(*s, m->house, entrance_door_id(*s, m->house), front, 0.0f);
}

void Person::GetEnteredHouseEntrancePosition(bool front, float& x, float& y, float& z) const {
    const Vector v = GetEnteredHouseEntrancePosition(front);
    x = v.x;
    y = v.y;
    z = v.z;
}

} // namespace oe::legacy_api
