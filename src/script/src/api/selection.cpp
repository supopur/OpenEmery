// Selection, visibility, commandability, SetPosition and squad list checks.
// Every state change goes through sim commands; reads come from sim::World.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cstdint>
#include <tuple>
#include <utility>
#include <vector>

namespace oe::legacy_api {
namespace {

bool has_flag(const Actor& a, sim::ObjectFlag flag) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    const std::uint32_t slot = s && id ? s->world().slot(id) : sim::World::kNoSlot;
    return slot != sim::World::kNoSlot && (s->world().flags(slot) & flag) != 0;
}

bool is_squad_vehicle(VehicleType vt) {
    // Likely: base/mod squad vehicle types; excludes VT_NOSQUAD, civilian traffic and VT_TV_HELI.
    const int v = static_cast<int>(vt);
    return (v >= VT_THW_FGRR_BKF && v <= VT_POLICE_GETAWAY) || (v >= VT_AMBULANCE_ITW && v <= VT_AMBULANCE_RTW) ||
           v == VT_THW_FGRR_RL || v == VT_THW_FGRR_TRL || v == VT_THW_FGRT_BH || v == VT_FIREFIGHTERS_GTF ||
           v == VT_POLICE_GTW || v == VT_AMBULANCE_TRANSEVAC || v == VT_ALL_SQUAD_VEHICLES;
}

bool is_police_vehicle(VehicleType vt) {
    // Likely: police squad vehicle types.
    return vt == VT_POLICE_SW || vt == VT_POLICE_MTW || vt == VT_POLICE_PHC || vt == VT_POLICE_STW ||
           vt == VT_POLICE_WAW || vt == VT_POLICE_GETAWAY || vt == VT_POLICE_GTW;
}

void classify_object(const sim::Simulation& s, sim::ObjectId id, bool& squad, bool& police_squad) {
    squad = false;
    police_squad = false;
    const std::uint32_t slot = s.world().slot(id);
    if (slot == sim::World::kNoSlot) {
        return;
    }
    const sim::ObjectKind kind = s.world().kind(slot);
    if (kind == sim::ObjectKind::Person) {
        const sim::PersonState* ps = s.persons().find(id);
        const model::UnitPrototype* u = s.unit(id);
        if (ps) {
            squad = ps->role == sim::PersonRole::Squad;
        } else if (u && u->person) {
            squad = u->person->role == static_cast<std::int32_t>(sim::PersonRole::Squad);
        }
        police_squad = squad && u && u->person && u->person->squad_type == 2;
    } else if (kind == sim::ObjectKind::Vehicle) {
        const model::UnitPrototype* u = s.unit(id);
        const VehicleType vt = u ? static_cast<VehicleType>(u->type) : VT_NOSQUAD;
        squad = is_squad_vehicle(vt);
        police_squad = is_police_vehicle(vt);
    }
}

} // namespace

// --- SetPosition -------------------------------------------------------------

void Actor::SetPosition(const Vector& pos) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::set_position(id, bridge::vec_from_legacy(pos));
    } else if (const sim::FireId fid = bridge::as_fire(*this)) {
        bridge::execute(sim::cmd::SetFirePosition{fid, bridge::vec_from_legacy(pos)});
    }
}

void FireObject::SetPosition(const Vector& pos) {
    if (const sim::FireId fid = bridge::as_fire(*this)) {
        bridge::execute(sim::cmd::SetFirePosition{fid, bridge::vec_from_legacy(pos)});
    }
}

void GameObject::SetPosition(const Vector& pos) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::set_position(id, bridge::vec_from_legacy(pos));
    }
}

void GameObject::SetPosition(const GameObject* target) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    const sim::ObjectId tid = bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::kNoObject;
    if (!s || !id || !tid) {
        return;
    }
    const std::uint32_t slot = s->world().slot(tid);
    if (slot != sim::World::kNoSlot) {
        bridge::set_position(id, s->world().position(slot));
    }
}

// --- Selection, visibility, commandability -----------------------------------

void GameObject::Select() {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetSelected{id, true});
    }
}

void GameObject::Deselect() {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetSelected{id, false});
    }
}

bool GameObject::IsSelected() const {
    // In a player's order: selected by that player; in the game's own scripts: by anybody.
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    return s && id && s->is_selected(id, s->script_player());
}

void GameObject::SetSelectable(bool selectable) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetSelectable{id, selectable});
    }
}

void GameObject::SetCommandable(bool commandable) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetCommandable{id, commandable});
    }
}

bool GameObject::IsCommandable() const {
    const auto* s = bridge::simulation();
    const auto id = bridge::as_object(*this);
    if (!s || !id) return false;
    // Mission scripts expect squad units to be commandable until explicitly disabled.
    // The separate permission check for raw player orders still requires kCommandable.
    const auto flags = s->world().flags(s->world().slot(id));
    return (flags & sim::kCommandable) || (!(flags & sim::kCommandabilitySet) && s->is_squad_unit(id));
}

// Hidden: treated as not drawn, not selectable, no collision (likely).
void GameObject::Hide() {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetHidden{id, true});
    }
}

void GameObject::Show() {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetHidden{id, false});
    }
}

bool GameObject::IsHidden() const {
    return has_flag(*this, sim::kHidden);
}

// Lists of actors hand out Actor, which the SDK gives the same three.
void Actor::Hide() {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetHidden{id, true});
    }
}

void Actor::Show() {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetHidden{id, false});
    }
}

bool Actor::IsHidden() {
    return has_flag(*this, sim::kHidden);
}

// --- GameObjectList squad checks ---------------------------------------------

bool GameObjectList::ContainsSquad() const {
    sim::Simulation* s = bridge::simulation();
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    if (!s || !items) {
        return false;
    }
    for (const auto& item : *items) {
        if (item.kind != bridge::kObject) {
            continue;
        }
        bool squad = false;
        bool police = false;
        classify_object(*s, sim::ObjectId{item.id}, squad, police);
        if (squad) {
            return true;
        }
    }
    return false;
}

bool GameObjectList::ContainsPoliceSquad() const {
    sim::Simulation* s = bridge::simulation();
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    if (!s || !items) {
        return false;
    }
    for (const auto& item : *items) {
        if (item.kind != bridge::kObject) {
            continue;
        }
        bool squad = false;
        bool police = false;
        classify_object(*s, sim::ObjectId{item.id}, squad, police);
        if (police) {
            return true;
        }
    }
    return false;
}

bool GameObjectList::ContainsNonSquad() const {
    sim::Simulation* s = bridge::simulation();
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    if (!s || !items) {
        return false;
    }
    for (const auto& item : *items) {
        if (item.kind != bridge::kObject) {
            continue;
        }
        const sim::ObjectId id{item.id};
        if (s->world().slot(id) == sim::World::kNoSlot) {
            continue;
        }
        bool squad = false;
        bool police = false;
        classify_object(*s, id, squad, police);
        if (!squad) {
            return true;
        }
    }
    return false;
}

// --- Game selection ----------------------------------------------------------

namespace Game {

// **likely**: a selected paramedic who carries or leads a casualty.
bool IsParamedicWithInjuredInSelection(GameObject*) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    bool found = false;
    s->world().for_each_selected(s->script_player(), [&](sim::ObjectId id) {
        const sim::PersonState* p = s->persons().find(id);
        found = found || (p && p->paramedic_team && p->carrying);
    });
    return found;
}

int GetNumSelectedGameObjects() {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return 0;
    }
    int count = 0;
    s->world().for_each_selected(s->script_player(), [&](sim::ObjectId) { ++count; });
    return count;
}

GameObjectList GetSelectedGameObjects() {
    GameObjectList out;
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return out;
    }
    std::vector<bridge::HandleItem> items;
    s->world().for_each_selected(s->script_player(), [&](sim::ObjectId id) {
        items.push_back({bridge::kObject, id.value});
    });
    // Preserve the original world-slot order, including after a swap on removal.
    std::ranges::sort(items, {}, [&](const bridge::HandleItem& item) {
        return s->world().slot(sim::ObjectId{item.id});
    });
    std::tie(out.oe_list_id_, out.oe_list_gen_) = bridge::alloc_list(std::move(items));
    return out;
}

void SetObjectsSelectable(bool selectable) {
    bridge::execute(sim::cmd::SetObjectsSelectable{selectable});
}

} // namespace Game

} // namespace oe::legacy_api

namespace oe::legacy_api {

// Scripts give floating scenery boat terrain before assigning it a current.
bool Actor::SetTerrain(TerrainClass terrain) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    if (!s || !id || terrain < TERRAIN_ANYTHING || terrain >= TERRAIN_NUMCLASSES) {
        return false;
    }
    const std::uint32_t slot = s->world().slot(id);
    if (slot == sim::World::kNoSlot) return false;
    const bool debris = s->world().kind(slot) == sim::ObjectKind::Object &&
                        (terrain == TERRAIN_BOAT || terrain == TERRAIN_SHIP);
    if (!debris && s->world().mover_index(slot) == sim::World::kNoSlot) return false;
    bridge::execute(sim::cmd::SetMoverClass{id, static_cast<std::uint8_t>(terrain)});
    return true;
}

} // namespace oe::legacy_api

namespace oe::legacy_api {

// A virtual object's terrain type: mods close the road to traffic with "TLRed" and open it
// with "Freely accessible".
bool Actor::SetVirtualObjectTerrain(const char* terrain) {
    sim::Simulation* s = bridge::simulation();
    const auto area = bridge::as_area(*this);
    if (!s || !area || !terrain) {
        return false;
    }
    bridge::execute(sim::cmd::SetAreaTerrain{static_cast<std::uint32_t>(*area), terrain});
    return true;
}

} // namespace oe::legacy_api
