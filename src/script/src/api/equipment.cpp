// Equipment, hoses, hydrants, cooling (docs/legacy/scripts.md, "Engine functions to
// implement first", chain 4; docs/sim.md, "Equipment and hoses"). Every change is a sim
// command; queries read the simulation.
#include "api/bridge.hpp"

#include "legacy_api.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>

namespace oe::legacy_api {
namespace {

// The legacy ObjectFlag bit of hidden objects, read from the world's hidden flag.
constexpr std::uint32_t kFlagHidden = 8192; // OF_HIDDEN

sim::Simulation* bound(const Actor& a, sim::ObjectId& id) {
    sim::Simulation* s = bridge::simulation();
    id = bridge::as_object(a);
    return s && id && s->world().exists(id) ? s : nullptr;
}

bool is_kind(const sim::Simulation& s, sim::ObjectId id, sim::ObjectKind k) {
    const std::uint32_t slot = s.world().slot(id);
    return slot != sim::World::kNoSlot && s.world().kind(slot) == k;
}

GameObject object_handle(sim::ObjectId id) {
    GameObject g;
    if (id) {
        g.oe_id_ = id.value;
        g.oe_kind_ = bridge::kObject;
    }
    return g;
}

template <class C> void push(C c) {
    bridge::execute(std::move(c));
}

// The flags scripts see: the prototype's (or as set), and hidden as the world has it.
std::uint32_t flags_of(const sim::Simulation& s, sim::ObjectId id) {
    std::uint32_t f = s.object_flags(id);
    if (s.world().flags(s.world().slot(id)) & sim::kHidden) {
        f |= kFlagHidden;
    }
    return f;
}

void set_flags(const Actor& a, std::uint32_t flags) {
    sim::ObjectId id;
    if (bound(a, id)) {
        push(sim::cmd::SetObjectFlags{id, flags});
    }
}

// Water per second (legacy extinguishing energy) for cooling: as Extinguish uses for a
// hose (20), an extinguisher (12.5) and a vehicle (25).
float cool_energy(const sim::Simulation& s, sim::ObjectId id) {
    if (is_kind(s, id, sim::ObjectKind::Vehicle)) {
        return 25;
    }
    return s.equipment(id) & model::kEquipFireExtinguisher ? 12.5f : 20.0f;
}

} // namespace

// --- GameObject: equipment ---------------------------------------------------

EquipmentType GameObject::GetEquipment() const {
    sim::ObjectId id;
    const sim::Simulation* s = bound(*this, id);
    return static_cast<EquipmentType>(s ? s->equipment(id) : 0u);
}

bool GameObject::IsEquipped() const {
    return GetEquipment() != EQUIP_NONE;
}

void GameObject::RemoveEquipment() {
    sim::ObjectId id;
    if (bound(*this, id)) {
        push(sim::cmd::SetEquipment{id, 0});
    }
}

void GameObject::SetEquipment(EquipmentType equipment) {
    sim::ObjectId id;
    if (bound(*this, id)) {
        push(sim::cmd::SetEquipment{id, static_cast<std::uint32_t>(equipment)});
    }
}

void GameObject::PushActionGetEquipment(ActionInsertMode mode, Actor* source, EquipmentType equipment) {
    const sim::ObjectId id = bridge::as_object(*this);
    const sim::ObjectId sid = bridge::valid_ptr(source) ? bridge::as_object(*source) : sim::kNoObject;
    if (id && sid) {
        push(sim::cmd::GetEquipment{id, sid, static_cast<std::uint32_t>(equipment), bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionRemoveEquipment(ActionInsertMode mode) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        push(sim::cmd::RemoveEquipment{id, bridge::insert_mode(mode)});
    }
}

// The float is the time it takes, in seconds (likely: UseRoadBlock's comment says so).
void GameObject::PushActionUseEquipment(ActionInsertMode mode, Actor* target, int child, float seconds) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (!id || !bridge::valid_ptr(target) || !bridge::as_object(*target)) {
        return;
    }
    sim::cmd::UseEquipment c;
    c.person = id;
    c.target = bridge::as_object(*target);
    c.child = child;
    c.point = bridge::vec_from_legacy(target->GetPosition());
    c.seconds = std::isfinite(seconds) ? std::max(0.0f, seconds) : 0.0f;
    c.insert = bridge::insert_mode(mode);
    push(std::move(c));
}

void GameObject::PushActionUseEquipment(ActionInsertMode mode, const Vector& point, float seconds) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        sim::cmd::UseEquipment c;
        c.person = id;
        c.point = bridge::vec_from_legacy(point);
        c.seconds = std::isfinite(seconds) ? std::max(0.0f, seconds) : 0.0f;
        c.insert = bridge::insert_mode(mode);
        push(std::move(c));
    }
}

// --- GameObject: flags -------------------------------------------------------

bool GameObject::IsFlagSet(int flag) const {
    sim::ObjectId id;
    const sim::Simulation* s = bound(*this, id);
    return s && flag != 0 && (flags_of(*s, id) & static_cast<std::uint32_t>(flag)) == static_cast<std::uint32_t>(flag);
}

void GameObject::SetFlag(int flag) {
    sim::ObjectId id;
    if (const sim::Simulation* s = bound(*this, id)) {
        set_flags(*this, s->object_flags(id) | static_cast<std::uint32_t>(flag));
        if (static_cast<std::uint32_t>(flag) & kFlagHidden) { // the flag is how scripts hide, too
            bridge::execute(sim::cmd::SetHidden{id, true});
        }
    }
}

void GameObject::ClearFlag(int flag) {
    sim::ObjectId id;
    if (const sim::Simulation* s = bound(*this, id)) {
        set_flags(*this, s->object_flags(id) & ~static_cast<std::uint32_t>(flag));
        if (static_cast<std::uint32_t>(flag) & kFlagHidden) {
            bridge::execute(sim::cmd::SetHidden{id, false});
        }
    }
}

void GameObject::SetFlags(int flags) {
    set_flags(*this, static_cast<std::uint32_t>(flags));
}

void GameObject::ClearFlags() {
    set_flags(*this, 0);
}

// --- GameObject: hoses and hydrants ------------------------------------------

// A person: the id of the connected hose it holds; a hydrant or vehicle: of a hose on it.
// 0: none.
int GameObject::GetFirehoseID() const {
    sim::ObjectId id;
    const sim::Simulation* s = bound(*this, id);
    if (!s) {
        return 0;
    }
    const sim::Hose* h = s->hose_of(id);
    if (!h) {
        h = s->hose_at(id);
    }
    return h ? static_cast<int>(h->id) : 0;
}

// What the person's hose is connected to: a hydrant or a vehicle (invalid if none).
GameObject GameObject::GetHydrant() {
    sim::ObjectId id;
    const sim::Simulation* s = bound(*this, id);
    const sim::Hose* h = s ? s->hose_of(id) : nullptr;
    return object_handle(h ? h->source : sim::kNoObject);
}

bool GameObject::IsHydrant() const {
    sim::ObjectId id;
    const sim::Simulation* s = bound(*this, id);
    return s && s->is_hydrant(id);
}

bool GameObject::IsHydrantInUse() const {
    sim::ObjectId id;
    const sim::Simulation* s = bound(*this, id);
    return s && s->hydrant_in_use(id);
}

void GameObject::PushActionCheckFreeConnector(ActionInsertMode mode, Actor* vehicle) {
    const sim::ObjectId id = bridge::as_object(*this);
    const sim::ObjectId vid = bridge::valid_ptr(vehicle) ? bridge::as_object(*vehicle) : sim::kNoObject;
    if (id && vid) {
        push(sim::cmd::CheckFreeConnector{id, vid, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionMoveWithHose(ActionInsertMode mode, const Vector& target) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        push(sim::cmd::MoveWithHose{id, bridge::vec_from_legacy(target), bridge::insert_mode(mode),
                                    id == bridge::order_unit()});
    }
}

// --- GameObject: cooling and the ladder's base -------------------------------

void GameObject::PushActionCool(ActionInsertMode mode, Actor* target) {
    sim::ObjectId id;
    sim::Simulation* s = bound(*this, id);
    const sim::ObjectId tid = bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::kNoObject;
    if (!s || !tid) {
        return;
    }
    const auto& fp = s->fire().params();
    sim::cmd::CoolAction c;
    c.object = id;
    c.target = tid;
    const long agent = std::lround(fp.hand_agent);
    c.agent = agent >= 0 && agent < static_cast<long>(sim::kAgentCount) ? static_cast<sim::Agent>(agent)
                                                                         : sim::Agent::WaterSpray;
    c.mode = sim::ExtinguishMode::Hand;
    c.rate = cool_energy(*s, id) * fp.legacy_flow_per_energy;
    c.insert = bridge::insert_mode(mode);
    push(std::move(c));
}

void GameObject::PushActionTurnBase(ActionInsertMode mode, Actor* target) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (id && bridge::valid_ptr(target) && (bridge::as_object(*target) || bridge::as_fire(*target))) {
        push(sim::cmd::TurnBase{id, bridge::vec_from_legacy(target->GetPosition()), bridge::insert_mode(mode)});
    }
}

// --- Person ------------------------------------------------------------------

// The house an object inside an open house belongs to (its furniture, its floors). The
// simulation has no such link yet, so every object is outside any house: -1, which is
// what the base Extinguish script needs to let a hose put out an ordinary object.
int GameObject::GetParentHouseID() const {
    return -1;
}

// --- Vehicle -----------------------------------------------------------------

// Close enough to put water on the target from where it stands: the reach of the
// extinguishing action the scripts push next (PushActionExtinguish, PushActionCool).
bool Vehicle::CheckExtinguishDistance(const GameObject& target) {
    sim::ObjectId id;
    const sim::Simulation* s = bound(*this, id);
    const sim::ObjectId tid = bridge::as_object(target);
    if (!s || !tid || !s->world().exists(tid)) {
        return false;
    }
    const auto& w = s->world();
    return sim::distance_xy(w.position(w.slot(id)), w.position(w.slot(tid))) <= s->fire().params().hand_range;
}

bool Vehicle::IsConnectorFree() const {
    sim::ObjectId id;
    const sim::Simulation* s = bound(*this, id);
    return s && s->free_connector(id, s->world().position(s->world().slot(id))) >= 0;
}

int Vehicle::GetNumUsedConnectors() const {
    sim::ObjectId id;
    const sim::Simulation* s = bound(*this, id);
    return s ? static_cast<int>(s->used_connectors(id)) : 0;
}

bool Vehicle::IsUsingConnector(GameObject* person) {
    sim::ObjectId id;
    const sim::Simulation* s = bound(*this, id);
    const sim::Hose* h = s && bridge::valid_ptr(person) ? s->hose_of(bridge::as_object(*person)) : nullptr;
    return h && h->source == id && h->connector >= 0;
}

// Where the person stands to work at the connector its hose is on.
bool Vehicle::GetUsedConnectorPosition(GameObject* person, Vector& out) {
    sim::ObjectId id;
    const sim::Simulation* s = bound(*this, id);
    const sim::Hose* h = s && bridge::valid_ptr(person) ? s->hose_of(bridge::as_object(*person)) : nullptr;
    if (!h || h->source != id || h->connector < 0) {
        return false;
    }
    const auto p = s->connector_stand_point(id, h->connector, 40);
    if (!p) {
        return false;
    }
    out = bridge::vec_to_legacy(*p);
    return true;
}

// --- Game --------------------------------------------------------------------

// A hydrant without a hose, or a free connector on a water tender (CPE_FREE_HOSE_CONNECTION).
bool Game::ExistsFreeHoseConnection() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const auto& w = s->world();
    for (std::uint32_t slot = 0; slot < w.size(); ++slot) {
        const sim::ObjectId id = w.id(slot);
        if ((s->is_hydrant(id) && !s->hydrant_in_use(id)) || s->free_connector(id, w.position(slot)) >= 0) {
            return true;
        }
    }
    return false;
}

} // namespace oe::legacy_api
