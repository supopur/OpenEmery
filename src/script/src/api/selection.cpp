// Selection, visibility, commandability, SetPosition and squad list checks.
// Every state change goes through sim commands; reads come from sim::World.
#include "api/bridge.hpp"

#include "legacy_api.hpp"
#include "oe/sim/crew.hpp"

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

enum class ListTest { Squad, Police, Civilian };

bool contains_unit(const GameObjectList& list, ListTest test) {
    const auto* s = bridge::simulation();
    const auto* items = bridge::read_list(list.oe_list_id_, list.oe_list_gen_);
    if (!s || !items) return false;
    const auto& world = s->world();
    for (const auto& item : *items) {
        if (item.kind != bridge::kObject) continue;
        const sim::ObjectId id{item.id};
        const auto slot = world.slot(id);
        if (slot == sim::World::kNoSlot) continue;
        if (world.kind(slot) == sim::ObjectKind::Vehicle) {
            const auto type = s->vehicle_type(id);
            if (test == ListTest::Squad && type != VT_NOSQUAD && (type < VT_TAXI || type > VT_TV_HELI))
                return true;
            // A supplied getaway is a police vehicle but does not count as a police squad.
            if (test == ListTest::Police &&
                ((type >= VT_POLICE_SW && type <= VT_POLICE_WAW) || type == VT_POLICE_GTW))
                return true;
        } else if (const auto* p = s->persons().find(id)) {
            if (test == ListTest::Civilian && p->role == sim::PersonRole::Civilian) return true;
            if (p->role != sim::PersonRole::Squad) continue;
            if (test == ListTest::Squad) return true;
            if (test == ListTest::Police) {
                const auto* unit = s->unit(id);
                if (unit && unit->person && unit->type >= PT_SHOOTER && unit->type <= PT_POLICEMEN)
                    return true;
                if (sim::has_crew_command(world, slot, s->compat_rules(), "police_commands",
                                          {"Arrest", "Aim", "ScoutHouse", "Negotiate", "Shoot"}))
                    return true;
            }
        }
    }
    return false;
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
    return contains_unit(*this, ListTest::Squad);
}

bool GameObjectList::ContainsPoliceSquad() const {
    return contains_unit(*this, ListTest::Police);
}

bool GameObjectList::ContainsNonSquad() const {
    return contains_unit(*this, ListTest::Civilian);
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
