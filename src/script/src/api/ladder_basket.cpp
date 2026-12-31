// Turntable ladder (DLK) basket and cannon, outriggers, water cannon and bucket (Stage S5).
// State lives in sim::World::ladder (src/sim/include/oe/sim/ladder.hpp); every change is a
// sim::cmd::PushLadder action.
#include "api/bridge.hpp"

#include "oe/model/vehicle_type.hpp"
#include "legacy_api.hpp"

#include <algorithm>

namespace oe::legacy_api {
namespace {

const sim::LadderState* ladder_of(const Actor& a) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    return s && id && s->world().exists(id) ? &s->world().ladder(id) : nullptr;
}

// The ladder whose basket the person stands in, or null.
const sim::LadderState* basket_of(const Actor& person) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(person);
    if (!s || !id || !s->in_basket(id)) {
        return nullptr;
    }
    return &s->world().ladder(s->world().mover(id)->vehicle);
}

void push(const Actor& self, sim::LadderOp op, ActionInsertMode mode, sim::ObjectId target = sim::kNoObject,
          oe::Vec3 point = {}, std::int32_t number = -1, bool flag = false) {
    const sim::ObjectId id = bridge::as_object(self);
    if (!id) {
        return;
    }
    if (op == sim::LadderOp::WaterOn || op == sim::LadderOp::WaterOff) {
        const auto* s = bridge::simulation();
        if (!s || !s->world().exists(id) || s->vehicle_type(id) != VT_POLICE_WAW) return;
    }
    sim::cmd::PushLadder c;
    c.object = id;
    c.op = op;
    c.target = target;
    c.point = point;
    c.number = number;
    c.flag = flag;
    c.insert = bridge::insert_mode(mode);
    bridge::execute(std::move(c));
}

sim::ObjectId target_id(Actor* t) {
    return bridge::valid_ptr(t) ? bridge::as_object(*t) : sim::kNoObject;
}

bool has_monitor(const Vehicle& v) {
    const auto* s = bridge::simulation();
    const auto id = bridge::as_object(v);
    if (!s || !id || !s->world().exists(id)) return false;
    const auto type = s->vehicle_type(id);
    return type == model::vehicle_type::kTlf || type == model::vehicle_type::kFlb ||
           type == model::vehicle_type::kLpf;
}

} // namespace

void Vehicle::SetWaterStreamStartWidth(float width) {
    if (has_monitor(*this))
        bridge::execute(sim::cmd::SetWaterAir{bridge::as_object(*this), sim::WaterAirValue::StreamStartWidth, width});
}

void Vehicle::SetWaterStreamEndWidth(float width) {
    if (has_monitor(*this))
        bridge::execute(sim::cmd::SetWaterAir{bridge::as_object(*this), sim::WaterAirValue::StreamEndWidth, width});
}

float Vehicle::GetWaterStreamStartWidth() const {
    return has_monitor(*this) ? bridge::simulation()->world().water_air(bridge::as_object(*this)).stream_start_width : -1;
}

float Vehicle::GetWaterStreamEndWidth() const {
    return has_monitor(*this) ? bridge::simulation()->world().water_air(bridge::as_object(*this)).stream_end_width : -1;
}

// --- GameObject --------------------------------------------------------------

void GameObject::PushActionBasketUp(ActionInsertMode mode) {
    push(*this, sim::LadderOp::BasketUp, mode);
}

// A vehicle lowers its basket; a person in the basket (when it is down) climbs out and
// walks to `pos`.
void GameObject::PushActionBasketDown(ActionInsertMode mode, const Vector& pos) {
    push(*this, sim::LadderOp::BasketDown, mode, sim::kNoObject, bridge::vec_from_legacy(pos));
}

void GameObject::PushActionEnterBasket(ActionInsertMode mode, Actor* vehicle) {
    if (const sim::ObjectId v = target_id(vehicle)) {
        push(*this, sim::LadderOp::EnterBasket, mode, v);
    }
}

void GameObject::PushActionUseCannon(ActionInsertMode mode) {
    push(*this, sim::LadderOp::UseCannon, mode);
}

void GameObject::PushActionStopUseCannon(ActionInsertMode mode) {
    push(*this, sim::LadderOp::StopUseCannon, mode);
}

void GameObject::PushActionWaterOn(ActionInsertMode mode) {
    push(*this, sim::LadderOp::WaterOn, mode);
}

void GameObject::PushActionWaterOff(ActionInsertMode mode) {
    push(*this, sim::LadderOp::WaterOff, mode);
}

bool GameObject::IsWaterCannonActive() {
    const sim::LadderState* l = ladder_of(*this);
    return l && l->water_on;
}

// The target is the house to set up at, or the vehicle itself (in the open).
void GameObject::PushActionInstall(ActionInsertMode mode, Actor* target) {
    push(*this, sim::LadderOp::Install, mode, target_id(target));
}

// A bridge truck sets up at an install point.
void GameObject::PushActionInstall(ActionInsertMode mode, int install_point) {
    push(*this, sim::LadderOp::Install, mode, sim::kNoObject, {}, install_point);
}

void GameObject::PushActionDeinstall(ActionInsertMode mode) {
    push(*this, sim::LadderOp::Deinstall, mode);
}

// `up` raises the bucket, false lowers it.
void GameObject::PushActionMoveBucket(ActionInsertMode mode, Actor* target, bool up) {
    push(*this, sim::LadderOp::MoveBucket, mode, target_id(target), {}, -1, up);
}

// --- Vehicle -----------------------------------------------------------------

bool Vehicle::IsInstalled() {
    const auto* s = bridge::simulation();
    const auto id = bridge::as_object(*this);
    if (!s || !id || !s->world().exists(id)) return false;
    // A GTF sets up by connecting a hose. Limited water scripts check this
    // before counting working lines, even on a pump with no outriggers.
    return s->world().ladder(id).installed ||
           (s->vehicle_type(id) == model::vehicle_type::kFireSquad && s->hose_at(id));
}

// -1 when set up in the open (or not at all).
int Vehicle::GetInstallTargetID() const {
    const sim::LadderState* l = ladder_of(*this);
    return l && l->install_target ? static_cast<int>(l->install_target.value) : -1;
}

bool Vehicle::IsBasketEmpty() {
    const sim::LadderState* l = ladder_of(*this);
    return !l || !l->basket_person;
}

bool Vehicle::IsCannonInUse() {
    const sim::LadderState* l = ladder_of(*this);
    return l && l->cannon_in_use;
}

// A bucket rests raised.
bool Vehicle::IsBucketUp() {
    const sim::LadderState* l = ladder_of(*this);
    return !l || l->bucket_up;
}

bool Vehicle::IsBucketMoving() {
    const sim::LadderState* l = ladder_of(*this);
    return l && l->bucket_moving;
}

bool Vehicle::IsReady() const {
    const auto* l = ladder_of(*this);
    if (!l || l->busy) return false;
    const auto* s = bridge::simulation();
    const auto id = bridge::as_object(*this);
    if (s->recovery_crane(id)) {
        // The crane can reposition while its arm is stowed, before
        // deploying the outriggers as well as after releasing a load.
        const auto* crane = s->world().mover(id);
        return crane && crane->carried_objects.empty();
    }
    return l->installed;
}

// --- Person ------------------------------------------------------------------

bool Person::IsInDLKBasket() {
    return basket_of(*this) != nullptr;
}

// A stationary basket can be left on the ground or at its installed window.
// DriveAwayPerson checks this before comparing the two house IDs.
bool Person::CanLeaveDLK() {
    const sim::LadderState* l = basket_of(*this);
    return l && !l->basket_moving && (!l->basket_up || (l->installed && l->install_target));
}

// Only where the basket is up at that very house.
bool Person::CanEnterHouseFromDLK(const OpenHouse* house) {
    const sim::LadderState* l = basket_of(*this);
    const sim::ObjectId h = bridge::valid_ptr(house) ? bridge::as_object(*house) : sim::kNoObject;
    return l && h && l->installed && l->basket_up && !l->basket_moving && l->install_target == h;
}

bool Person::CanUseDLKCannon() {
    const sim::LadderState* l = basket_of(*this);
    return l && l->installed && !l->busy && !l->basket_moving;
}

bool Person::CanStopUseDLKCannon() {
    const sim::LadderState* l = basket_of(*this);
    return l && l->cannon_in_use;
}

// The target is within the cannon's reach from the basket.
bool Person::CheckDLKExtinguishDistance(const Actor* target) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    if (!s || !id || !s->in_basket(id) || !bridge::valid_ptr(target)) {
        return false;
    }
    const oe::Vec3 t = bridge::vec_from_legacy(target->GetPosition());
    const oe::Vec3 b = s->world().position(s->world().slot(id));
    return sim::distance_xy(b, t) <= s->fire().params().cannon_range;
}

// The house the basket's ladder is set up at; -1 anywhere else.
int Person::GetEnteredCarTargetID() const {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    const sim::Mover* m = s && id ? s->world().mover(id) : nullptr;
    if (!m || !m->vehicle) {
        return -1;
    }
    const sim::ObjectId t = s->world().ladder(m->vehicle).install_target;
    return t ? static_cast<int>(t.value) : -1;
}

} // namespace oe::legacy_api
