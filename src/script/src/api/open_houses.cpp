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
#include <utility>
#include <vector>

namespace oe::legacy_api {
namespace {

constexpr float kDoorGap = 60.0f;
constexpr std::size_t kHouseBorrowRingSize = 256;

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

const sim::JumpPad* house_pad(const OpenHouse& house) {
    sim::ObjectId id;
    const auto* s = bound_house(house, id);
    return s ? s->house_jumppad(id) : nullptr;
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

int entrance_door_id(const sim::Simulation& s, sim::ObjectId house) {
    const auto* u = s.unit(house);
    const auto* door = u ? u->entrance_door() : nullptr;
    return door ? door->id : 0;
}

bool has_door(const sim::Simulation& s, sim::ObjectId house, int child) {
    const auto* u = s.unit(house);
    return u && u->house_door(child);
}

Vector door_position(const sim::Simulation& s, sim::ObjectId house, int child, bool front, float offset) {
    // `front` picks the side of the door, a positive offset the distance from it.
    const float gap = offset > 0 ? offset : kDoorGap;
    return bridge::vec_to_legacy(s.house_door_point(house, child, front ? gap : -gap).value_or(Vec3{}));
}

Vector entrance_position(const sim::Simulation& s, sim::ObjectId house, bool front, float offset) {
    const int child = entrance_door_id(s, house);
    // Without an entrance the house itself, never the map's origin.
    if (!child) return bridge::vec_to_legacy(s.world().position(s.world().slot(house)));
    return door_position(s, house, child, front, offset);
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

bool OpenHouse::HasJumppadTarget() const {
    sim::ObjectId id;
    const auto* s = bound_house(*this, id);
    return s && s->jumppad_target(id).has_value();
}

Vector OpenHouse::GetJumppadTarget() const {
    sim::ObjectId id;
    const auto* s = bound_house(*this, id);
    return s ? bridge::vec_to_legacy(s->jumppad_target(id).value_or(Vec3{})) : Vector{};
}

void OpenHouse::GetJumppadTarget(float& x, float& y, float& z) const {
    const Vector point = GetJumppadTarget();
    x = point.x;
    y = point.y;
    z = point.z;
}

bool OpenHouse::HasJumppad() const {
    return house_pad(*this) != nullptr;
}

bool OpenHouse::IsJumppadInstalling() const {
    const auto* pad = house_pad(*this);
    return pad && pad->state == sim::JumpPad::State::Installing;
}

bool OpenHouse::IsJumppadInstalled() const {
    const auto* pad = house_pad(*this);
    return pad && pad->state == sim::JumpPad::State::Installed;
}

bool OpenHouse::IsJumppadDeinstalling() const {
    const auto* pad = house_pad(*this);
    return pad && pad->state == sim::JumpPad::State::Deinstalling;
}

int OpenHouse::GetJumppadID() const {
    const auto* pad = house_pad(*this);
    return pad ? static_cast<int>(pad->object.value) : 0;
}

bool GameObject::IsJumppad() const {
    const auto* s = bridge::simulation();
    return s && s->jumppad(bridge::as_object(*this));
}

bool Game::ExistsInstalledJumppad() {
    const auto* s = bridge::simulation();
    return s && s->mission_counter_positive("Installed Jumppads");
}

bool Game::ExistsHouseForJumpad() {
    const auto* s = bridge::simulation();
    return s && s->mission_counter_positive("Houses for jumppad");
}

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
    sim::ObjectId id;
    const auto* s = bound_house(*this, id);
    const auto* u = s ? s->unit(id) : nullptr;
    return s && (!u || u->has_ground_entrance());
}

bool OpenHouse::IsEntranceDoor(int child) const {
    sim::ObjectId id;
    const auto* s = bound_house(*this, id);
    const auto* u = s ? s->unit(id) : nullptr;
    const auto* d = u ? u->house_door(child) : nullptr;
    return d && d->entrance;
}

int OpenHouse::GetChildID(int group) const {
    sim::ObjectId id;
    const auto* s = bound_house(*this, id);
    if (const auto* u = s ? s->unit(id) : nullptr) {
        for (const auto& d : u->doors) {
            if (d.group == group && d.attachment.empty()) return d.id;
        }
    }
    return -1;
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
    return entrance_position(*s, id, front, offset);
}

void OpenHouse::GetEntrancePosition(bool front, float& x, float& y, float& z) const {
    const Vector v = GetEntrancePosition(front, 0.0f);
    x = v.x;
    y = v.y;
    z = v.z;
}

bool OpenHouse::IsOpen() const {
    return IsCeilingOpen();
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
    const auto& doors = s->world().house_state(id).doors;
    const auto it = doors.find(door_id);
    return it != doors.end() && it->second.second;
}

void OpenHouse::OpenDoor(int door_id) {
    sim::ObjectId id;
    sim::Simulation* s = bound_house(*this, id);
    if (!s || !has_door(*s, id, door_id)) {
        return;
    }
    // Likely: a script opening a door also unlocks it (base mission 17 opens the lab this way).
    bridge::execute(sim::cmd::SetHouseState{id, door_id, true, false});
}

// Likely: collision on a shut door blocks entry until the door is
// opened or forced. The simulation represents this with its door lock.
void OpenHouse::SetDoorCollision(int child, bool enabled) {
    sim::ObjectId id;
    const auto* s = bound_house(*this, id);
    if (!s || !has_door(*s, id, child)) return;
    const auto& doors = s->world().house_state(id).doors;
    const auto it = doors.find(child);
    if (it != doors.end() && it->second.first) return;
    bridge::execute(sim::cmd::SetHouseState{id, child, false, enabled});
}

void OpenHouse::CloseDoor(int child) {
    sim::ObjectId id;
    if (bound_house(*this, id) && IsDoor(child) && !IsDoorLocked(child))
        bridge::execute(sim::cmd::SetHouseState{id, child, false, false});
}

bool OpenHouse::IsCeilingOpen() const {
    sim::ObjectId id;
    const auto* s = bound_house(*this, id);
    return s && (s->world().flags(s->world().slot(id)) & sim::kRoofOff);
}

void OpenHouse::ShowCeiling(bool show, bool operate_entrance, bool close_now) const {
    sim::ObjectId id;
    if (bound_house(*this, id))
        bridge::execute(sim::cmd::ShowCeiling{id, show, operate_entrance, close_now});
}

void OpenHouse::Close() {
    sim::ObjectId id;
    if (bound_house(*this, id))
        bridge::execute(sim::cmd::ShowCeiling{id, true, true, true, sim::cmd::CeilingOp::Close});
}

void OpenHouse::UpdateOpenCloseState() {
    sim::ObjectId id;
    if (bound_house(*this, id))
        bridge::execute(sim::cmd::ShowCeiling{id, true, true, true, sim::cmd::CeilingOp::Refresh});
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
    const auto* u = s->unit(m->house);
    return !u || u->has_ground_entrance();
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
    return entrance_position(*s, m->house, front, 0.0f);
}

void Person::GetEnteredHouseEntrancePosition(bool front, float& x, float& y, float& z) const {
    const Vector v = GetEnteredHouseEntrancePosition(front);
    x = v.x;
    y = v.y;
    z = v.z;
}

} // namespace oe::legacy_api
