// Pulling, towing, crane lifts, loading onto flatbeds and trailers, train waggons and taking
// prisoners or patients to the base (Stage S5, docs/sim.md "Towing"). Every action becomes a
// sim::cmd::PushOrder; queries read the movers of sim::World. Reach values are **likely**
// (sim::kCraneReach): the original's are unknown.
#include "api/bridge.hpp"
#include "oe/model/vehicle_type.hpp"

#include "legacy_api.hpp"
#include "oe/script/script_report.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace oe::legacy_api {
namespace {

using sim::OrderKind;

// A boat trailer backs down to here: stage radii from the stage centre, towards the water (likely).
constexpr float kTrailerUnloadFactor = 0.7f;

sim::ObjectId target_id(const Actor* target) {
    return bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::kNoObject;
}

void push_order(const Actor& self, ActionInsertMode mode, OrderKind kind, sim::ObjectId target = sim::kNoObject,
                oe::Vec3 point = {}) {
    const sim::ObjectId id = bridge::as_object(self);
    if (!id) {
        return;
    }
    sim::cmd::PushOrder c;
    c.object = id;
    c.kind = kind;
    c.target = target;
    c.point = point;
    c.insert = bridge::insert_mode(mode);
    bridge::execute(std::move(c));
}

const sim::Mover* mover_of(const Actor& a) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    return s && id ? s->world().mover(id) : nullptr;
}

// The vehicle type number of a vehicle, 0 if it is none.
std::int32_t type_of(const Actor& a) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    return s && id ? s->vehicle_type(id) : 0;
}

// True if `a` carries a vehicle (its load is a mover that drives).
bool carries_vehicle(const Actor& a) {
    sim::Simulation* s = bridge::simulation();
    const sim::Mover* m = mover_of(a);
    if (!s || !m) {
        return false;
    }
    for (const sim::ObjectId id : m->carried_objects) {
        const sim::Mover* l = s->world().mover(id);
        if (l && l->vehicle_like()) {
            return true;
        }
    }
    return false;
}

bool within_reach(const Actor& vehicle, oe::Vec3 p) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(vehicle);
    const std::uint32_t slot = s && id ? s->world().slot(id) : sim::World::kNoSlot;
    return slot != sim::World::kNoSlot && sim::distance_xy(s->world().position(slot), p) <= sim::kCraneReach;
}

bool can_drop(const Vehicle& v, oe::Vec3 p) {
    const sim::Mover* m = mover_of(v);
    return m && type_of(v) == model::vehicle_type::kBkf && !m->carried_objects.empty() &&
           within_reach(v, p);
}

bool unload_possible(const Vehicle& v, GameObject* obj) {
    const sim::Mover* m = mover_of(v);
    const sim::ObjectId id = target_id(obj);
    return m && id && std::find(m->carried_objects.begin(), m->carried_objects.end(), id) != m->carried_objects.end();
}

sim::ObjectId vehicle_object(const Vehicle& v) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(v);
    return s && id && bridge::is_kind(v, sim::ObjectKind::Vehicle) ? id : sim::kNoObject;
}

} // namespace

// --- GameObject: pulling ---------------------------------------------------------------

// The person drags an object behind it until it is told to stop (or is hurt).
void GameObject::PushActionPull(ActionInsertMode mode, Actor* target) {
    if (const sim::ObjectId t = target_id(target)) {
        push_order(*this, mode, OrderKind::Pull, t);
    }
}

void GameObject::PushActionStopPulling(ActionInsertMode mode) {
    push_order(*this, mode, OrderKind::StopPull);
}

bool GameObject::IsPulling() const {
    const sim::Mover* m = mover_of(*this);
    return m && m->pulling;
}

// --- GameObject: loading and cranes -----------------------------------------------------

// A crane or flatbed takes the target aboard; a vehicle sent to a trailer drives onto it
// (the base game uses both: loadup.script, UploadVehicle.script, ShipUpWater.script).
void GameObject::PushActionLoadUp(ActionInsertMode mode, Actor* target) {
    if (const sim::ObjectId t = target_id(target)) {
        push_order(*this, mode, OrderKind::LoadUp, t);
    }
}

void GameObject::PushActionUnload(ActionInsertMode mode, int stage_id) {
    if (stage_id >= 0 && type_of(*this) == model::vehicle_type::kBoatTrailer) {
        const auto* s = bridge::simulation();
        for (const auto& stage : s->landing_stages()) {
            if (!stage.trailer || stage.id != static_cast<std::uint32_t>(stage_id)) continue;
            if (auto spot = s->landing_point(stage, kTrailerUnloadFactor)) {
                sim::cmd::PushOrder c;
                c.object = bridge::as_object(*this);
                c.kind = OrderKind::Unload;
                c.point = *spot;
                c.flag_a = true;
                c.insert = bridge::insert_mode(mode);
                bridge::execute(std::move(c));
                return;
            }
            break;
        }
        script::report_rejected("PushActionUnload: no usable trailer stage " + std::to_string(stage_id));
        return;
    }
    push_order(*this, mode, OrderKind::Unload);
}

void GameObject::PushActionLiftWithCrane(ActionInsertMode mode, Actor* target) {
    if (const sim::ObjectId t = target_id(target)) {
        push_order(*this, mode, OrderKind::LiftWithCrane, t);
    }
}

void GameObject::PushActionDropWithCrane(ActionInsertMode mode, const Vector& point) {
    push_order(*this, mode, OrderKind::DropWithCrane, sim::kNoObject, bridge::vec_from_legacy(point));
}

// Norway's hospital script delivers a carried patient here, BFERF's jail script a prisoner.
// A vehicle delivers its arrested transports.
void GameObject::PushActionPutInBase(ActionInsertMode mode) {
    push_order(*this, mode, OrderKind::PutInBase);
}

// --- Vehicle ------------------------------------------------------------------------------

// The ladder basket of a turntable ladder (sim::LadderState): raised and not on its way.
bool Vehicle::IsUplifted() {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    if (!s || !id || !s->world().exists(id)) {
        return false;
    }
    const sim::LadderState& l = s->world().ladder(id);
    return l.basket_up && !l.basket_moving;
}

// On its way up or down.
bool Vehicle::IsUplifting() {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    return s && id && s->world().exists(id) && s->world().ladder(id).basket_moving;
}

// A trailer for equipment vehicles with one on its bed.
bool Vehicle::HasVehicleUploaded() {
    return type_of(*this) == model::vehicle_type::kThwTrailer && carries_vehicle(*this);
}

// A boat trailer with a boat on it.
bool Vehicle::HasBoatUploaded() {
    return type_of(*this) == model::vehicle_type::kBoatTrailer && carries_vehicle(*this);
}

// True if the crane could lift `obj` from where it stands: it carries nothing and the object
// is free and within sim::kCraneReach.
bool Vehicle::CanBeTaken(GameObject* obj) {
    sim::Simulation* s = bridge::simulation();
    const sim::Mover* m = mover_of(*this);
    const sim::ObjectId id = target_id(obj);
    const std::uint32_t slot = s && id ? s->world().slot(id) : sim::World::kNoSlot;
    if (!m || type_of(*this) != model::vehicle_type::kBkf || !m->carried_objects.empty() ||
        slot == sim::World::kNoSlot ||
        id == bridge::as_object(*this) || (s->world().flags(slot) & sim::kHidden)) {
        return false;
    }
    const sim::Mover* l = s->world().mover(id);
    const auto at = s->world().position(slot);
    return !(l && l->loaded_on) && at.z <= s->world().position(m->slot).z + 350 && within_reach(*this, at);
}

bool Vehicle::CanBeDropped(const Vector& point) const {
    return can_drop(*this, bridge::vec_from_legacy(point));
}

bool Vehicle::CanBeDropped(float x, float y, float z) {
    return can_drop(*this, {x, y, z});
}

bool Vehicle::CanBeDropped(GameObject* obj) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = target_id(obj);
    const std::uint32_t slot = s && id ? s->world().slot(id) : sim::World::kNoSlot;
    // The object overload probes a bulldozer's forward unloading space.
    // The two position overloads belong to the recovery crane.
    const auto* dozer = mover_of(*this);
    if (!dozer || type_of(*this) != model::vehicle_type::kBulldozer || slot == sim::World::kNoSlot ||
        dozer->id == id) return false;
    const auto extent = [&](std::uint32_t index, const sim::Mover* mover) {
        const float radius = s->world().radius_xy(index);
        return radius > 0 ? radius : (mover ? mover->params.length * 0.5f : 50.f);
    };
    const float gap = extent(dozer->slot, dozer) + extent(slot, s->world().mover(id)) + 50;
    auto point = s->world().position(dozer->slot);
    point.x += gap * std::cos(dozer->heading);
    point.y += gap * std::sin(dozer->heading);
    return s->place_free(id, point, dozer->heading);
}

// **likely**: unloading works whenever the vehicle carries `obj`; the original may also test
// the point (water for boats).
bool Vehicle::CheckUnloadPossible(GameObject* obj, const Vector&) const {
    return unload_possible(*this, obj);
}

bool Vehicle::CheckUnloadPossible(GameObject* obj, float, float, float) {
    return unload_possible(*this, obj);
}

// Couples `waggon` behind this train; the waggons follow in line.
bool Vehicle::AddTrainWaggon(GameObject* waggon) {
    const sim::ObjectId train = vehicle_object(*this);
    const sim::ObjectId w = target_id(waggon);
    if (!train || !w || train == w) {
        return false;
    }
    const sim::Mover* m = mover_of(*this);
    if (!m || std::find(m->waggons.begin(), m->waggons.end(), w) != m->waggons.end()) {
        return false; // already coupled
    }
    bridge::execute(sim::cmd::SetTrainWaggon{train, w, true});
    m = mover_of(*this);
    return m && std::find(m->waggons.begin(), m->waggons.end(), w) != m->waggons.end();
}

bool Vehicle::RemoveTrainWaggon(GameObject* waggon) {
    const sim::ObjectId train = vehicle_object(*this);
    const sim::ObjectId w = target_id(waggon);
    const sim::Mover* m = mover_of(*this);
    if (!train || !w || !m || std::find(m->waggons.begin(), m->waggons.end(), w) == m->waggons.end()) {
        return false;
    }
    bridge::execute(sim::cmd::SetTrainWaggon{train, w, false});
    return true;
}

int Vehicle::GetNumTrainWaggons() {
    const sim::Mover* m = mover_of(*this);
    return m ? static_cast<int>(m->waggons.size()) : 0;
}

} // namespace oe::legacy_api
