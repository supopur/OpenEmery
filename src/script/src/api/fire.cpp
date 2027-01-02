// Fire methods on GameObject, FireObject, Vehicle, Person, OpenHouse and Game.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>

namespace oe::legacy_api {
namespace {

sim::Agent agent_from_param(float v, sim::Agent fallback) {
    if (!std::isfinite(v)) {
        return fallback;
    }
    const long idx = std::lround(v);
    if (idx < 0 || idx >= static_cast<long>(sim::kAgentCount)) {
        return fallback;
    }
    return static_cast<sim::Agent>(idx);
}

// The generic orders also operate vehicle monitors. Keep the script's energy scale
// while selecting the same reach and agent for both extinguishing and cooling.
template <class Action>
void set_water_delivery(Action& cmd, const sim::FireParams& fp, bool vehicle, float energy) {
    cmd.mode = vehicle ? sim::ExtinguishMode::Cannon : sim::ExtinguishMode::Hand;
    cmd.agent = vehicle ? agent_from_param(fp.cannon_agent, sim::Agent::WaterJet)
                        : agent_from_param(fp.hand_agent, sim::Agent::WaterSpray);
    cmd.rate = energy * fp.legacy_flow_per_energy;
}

} // namespace

// --- GameObject fire & extinguishing -----------------------------------------

ObjectBurnStatus GameObject::GetBurningStatus() const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    if (!s || !oid) {
        return OBS_NORMAL;
    }
    return static_cast<ObjectBurnStatus>(s->fire().burn_status(oid));
}

void GameObject::Burn() {
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::Ignite{oid, {}, 0.0f});
    }
}

void GameObject::StopBurning() {
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::StopBurning{oid, {}});
    }
}

bool GameObject::IsBurning() {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    return s && oid && s->fire().is_burning(oid);
}

bool GameObject::IsCompletelyBurning() {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    return s && oid && s->fire().is_completely_burning(oid);
}

bool GameObject::IsBurningInside() {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    return s && oid && s->fire().is_burning_inside(oid);
}

bool GameObject::IsBurningOutside() {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    return s && oid && s->fire().is_burning_outside(oid);
}

void GameObject::SetFireObjectBurning(const char* name) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    if (!s || !oid || !name) {
        return;
    }
    if (const sim::FireId fid = s->fire().fire_child(oid, name)) {
        bridge::execute(sim::cmd::Ignite{oid, fid, 0.0f});
    }
}

bool GameObject::IsFireObjectBurning(const char* name) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    if (!s || !oid || !name) {
        return false;
    }
    const sim::FireId fid = s->fire().fire_child(oid, name);
    if (!fid) {
        return false;
    }
    const auto info = s->fire().fire(fid);
    return info && info->burning;
}

FireObject GameObject::GetFireChild(const char* name) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    if (!s || !oid || !name) {
        return {};
    }
    return bridge::make_fire_object(s->fire().fire_child(oid, name));
}

FireObject GameObject::GetFireChild(int index) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    if (!s || !oid || index < 0) {
        return {};
    }
    return bridge::make_fire_object(s->fire().fire_child(oid, static_cast<std::size_t>(index)));
}

int GameObject::GetNumFireChilds() {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    return (s && oid) ? static_cast<int>(s->fire().num_fire_children(oid)) : 0;
}

int GameObject::GetNumActiveFireChilds() const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    if (!s || !oid) {
        return 0;
    }
    if (bridge::is_kind(*this, sim::ObjectKind::Vehicle)) return s->fire().destroyed(oid) ? 0 : 1;
    return static_cast<int>(s->fire().num_active_fire_children(oid));
}

bool GameObject::HasFireChilds() const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    return s && oid && s->fire().num_fire_children(oid) > 0;
}

void GameObject::Explode() {
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::Explode{oid, 0.0f});
    }
}

void GameObject::Explode(float force) {
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::Explode{oid, std::max(0.0f, force)});
    }
}

void GameObject::PushActionExtinguish(ActionInsertMode mode, Actor* target, float energy) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId caller = bridge::as_object(*this);
    if (!s || !caller || !bridge::valid_ptr(target)) {
        return;
    }
    const sim::ObjectId target_obj = bridge::as_object(*target);
    const sim::FireId target_fire = bridge::as_fire(*target);
    if (!target_obj && !target_fire) {
        return;
    }
    sim::cmd::ExtinguishAction cmd;
    cmd.object = caller;
    cmd.target = target_obj;
    cmd.fire = target_fire;
    if (target_fire) {
        if (const auto info = s->fire().fire(target_fire)) {
            cmd.target = info->object;
            cmd.point = info->position;
        }
    } else {
        cmd.point = bridge::vec_from_legacy(target->GetPosition());
    }
    const bool vehicle = bridge::is_kind(*this, sim::ObjectKind::Vehicle);
    set_water_delivery(cmd, s->fire().params(), vehicle, energy > 0.0f ? energy : 20.0f);
    cmd.plain_order = true;
    cmd.insert = bridge::insert_mode(mode);
    bridge::execute(std::move(cmd));
}

void GameObject::PushActionCool(ActionInsertMode mode, Actor* target) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId caller = bridge::as_object(*this);
    const sim::ObjectId tid = bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::kNoObject;
    if (!s || !caller || !s->world().exists(caller) || !tid) {
        return;
    }
    const bool vehicle = bridge::is_kind(*this, sim::ObjectKind::Vehicle);
    const float energy = vehicle ? 25.0f
                                 : (s->equipment(caller) & model::kEquipFireExtinguisher ? 12.5f : 20.0f);
    sim::cmd::CoolAction cmd;
    cmd.object = caller;
    cmd.target = tid;
    set_water_delivery(cmd, s->fire().params(), vehicle, energy);
    cmd.insert = bridge::insert_mode(mode);
    bridge::execute(std::move(cmd));
}

void GameObject::PushActionCannonExtinguish(ActionInsertMode mode, Actor* target, float energy, bool cool) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId caller = bridge::as_object(*this);
    if (!s || !caller || !bridge::valid_ptr(target)) {
        return;
    }
    const sim::ObjectId target_obj = bridge::as_object(*target);
    const sim::FireId target_fire = bridge::as_fire(*target);
    if (!target_obj && !target_fire) {
        return;
    }
    sim::cmd::ExtinguishAction cmd;
    cmd.object = caller;
    cmd.target = target_obj;
    cmd.fire = target_fire;
    if (target_fire) {
        if (const auto info = s->fire().fire(target_fire)) {
            cmd.target = info->object;
            cmd.point = info->position;
        }
    } else {
        cmd.point = bridge::vec_from_legacy(target->GetPosition());
    }
    const auto& fp = s->fire().params();
    cmd.agent = agent_from_param(fp.cannon_agent, sim::Agent::WaterJet);
    cmd.mode = sim::ExtinguishMode::Cannon;
    cmd.cool_target = cool;
    const float scale = (energy <= 0.0f) ? 1.0f : (energy <= 1.0f ? energy / 0.25f : energy / 25.0f);
    cmd.rate = scale * (s->fire().original() ? 25.0f * fp.legacy_flow_per_energy : fp.legacy_cannon_flow);
    cmd.insert = bridge::insert_mode(mode);
    bridge::execute(std::move(cmd));
}

void GameObject::PushActionAirExtinguish(ActionInsertMode mode, const Vector& target) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId caller = bridge::as_object(*this);
    if (!s || !caller) {
        return;
    }
    const auto& fp = s->fire().params();
    sim::cmd::ExtinguishAction cmd;
    cmd.object = caller;
    cmd.point = bridge::vec_from_legacy(target);
    cmd.agent = agent_from_param(fp.air_agent, sim::Agent::WaterSpray);
    cmd.mode = sim::ExtinguishMode::Air;
    cmd.rate = fp.air_drop_litres;
    cmd.insert = bridge::insert_mode(mode);
    bridge::execute(std::move(cmd));
}

// --- FireObject --------------------------------------------------------------

bool FireObject::IsValid() const {
    return static_cast<bool>(bridge::as_fire(*this));
}

void FireObject::Burn() {
    sim::Simulation* s = bridge::simulation();
    const sim::FireId fid = bridge::as_fire(*this);
    if (!s || !fid) {
        return;
    }
    if (const auto info = s->fire().fire(fid)) {
        bridge::execute(sim::cmd::Ignite{info->object, fid, 0.0f});
    }
}

void FireObject::SetMaterial(const char* name) {
    sim::Simulation* s = bridge::simulation();
    const sim::FireId fid = bridge::as_fire(*this);
    if (!s || !fid || !name || !*name) {
        return;
    }
    if (const auto info = s->fire().fire(fid)) {
        bridge::execute(sim::cmd::SetFireMaterial{info->object, fid, name});
    }
}

void FireObject::SetTemperature(float temp) {
    sim::Simulation* s = bridge::simulation();
    const sim::FireId fid = bridge::as_fire(*this);
    if (!s || !fid || !std::isfinite(temp)) {
        return;
    }
    if (const auto info = s->fire().fire(fid)) {
        bridge::execute(sim::cmd::SetFireValue{info->object, fid, sim::FireValue::Temperature, temp});
    }
}

void FireObject::Large() {
    sim::Simulation* s = bridge::simulation();
    const sim::FireId fid = bridge::as_fire(*this);
    if (!s || !fid) {
        return;
    }
    if (const auto info = s->fire().fire(fid)) {
        const auto field = s->fire().original() ? sim::FireValue::Large : sim::FireValue::Temperature;
        bridge::execute(sim::cmd::SetFireValue{info->object, fid, field, info->max_temperature});
    }
}

float FireObject::GetMaxMaterialTemperature() const {
    sim::Simulation* s = bridge::simulation();
    const sim::FireId fid = bridge::as_fire(*this);
    if (!s || !fid) {
        return 0.0f;
    }
    const auto info = s->fire().fire(fid);
    return info ? info->max_temperature : 0.0f;
}

void FireObject::Stop() {
    sim::Simulation* s = bridge::simulation();
    const sim::FireId fid = bridge::as_fire(*this);
    if (!s || !fid) {
        return;
    }
    if (const auto info = s->fire().fire(fid)) {
        bridge::execute(sim::cmd::StopBurning{info->object, fid});
    }
}

bool FireObject::IsBurning() {
    sim::Simulation* s = bridge::simulation();
    const sim::FireId fid = bridge::as_fire(*this);
    if (!s || !fid) {
        return false;
    }
    const auto info = s->fire().fire(fid);
    return info && info->burning;
}

bool FireObject::IsBurned() {
    sim::Simulation* s = bridge::simulation();
    const sim::FireId fid = bridge::as_fire(*this);
    if (!s || !fid) {
        return false;
    }
    const auto info = s->fire().fire(fid);
    return info && info->burnt_out;
}

void FireObject::SetMaterial(const char* name) {
    if (const auto id = bridge::as_fire(*this); id && name) {
        bridge::execute(sim::cmd::SetFireMaterial{id, name});
    }
}

void FireObject::SetActive(bool active) {
    sim::Simulation* s = bridge::simulation();
    const sim::FireId fid = bridge::as_fire(*this);
    if (!s || !fid) {
        return;
    }
    if (const auto info = s->fire().fire(fid)) {
        bridge::execute(
            sim::cmd::SetFireValue{info->object, fid, sim::FireValue::Active, active ? 1.0f : 0.0f});
    }
}

void FireObject::Restart() {
    sim::Simulation* s = bridge::simulation();
    const sim::FireId fid = bridge::as_fire(*this);
    if (!s || !fid) {
        return;
    }
    if (const auto info = s->fire().fire(fid)) {
        bridge::execute(sim::cmd::SetFireValue{info->object, fid, sim::FireValue::Fuel, 1.0f});
        bridge::execute(sim::cmd::SetFireValue{info->object, fid, sim::FireValue::Active, 1.0f});
        bridge::execute(sim::cmd::Ignite{info->object, fid, 0.0f});
    }
}

Vector FireObject::GetPosition() const {
    return bridge::position_of(*this);
}

float FireObject::GetEnergy() const {
    sim::Simulation* s = bridge::simulation();
    const sim::FireId fid = bridge::as_fire(*this);
    if (!s || !fid) {
        return 0.0f;
    }
    const auto info = s->fire().fire(fid);
    return info && info->start_fuel_mj > 0 ? info->fuel_mj / info->start_fuel_mj : 0.0f;
}

void FireObject::SetEnergy(float energy) {
    sim::Simulation* s = bridge::simulation();
    const sim::FireId fid = bridge::as_fire(*this);
    if (!s || !fid || !std::isfinite(energy)) {
        return;
    }
    if (const auto info = s->fire().fire(fid)) {
        bridge::execute(
            sim::cmd::SetFireValue{info->object, fid, sim::FireValue::Fuel, energy});
    }
}

// --- Vehicle -----------------------------------------------------------------

Vehicle::Vehicle() = default;

Vehicle::Vehicle(const Actor* other) {
    if (bridge::valid_ptr(other) && other->oe_kind_ == bridge::kObject &&
        !bridge::is_other_kind(*other, sim::ObjectKind::Vehicle)) {
        oe_id_ = other->oe_id_;
        oe_kind_ = other->oe_kind_;
    }
}

Vehicle::Vehicle(const GameObject* other) : Vehicle(static_cast<const Actor*>(other)) {}

Vehicle::~Vehicle() = default;

bool Vehicle::IsValid() const {
    return bridge::is_kind(*this, sim::ObjectKind::Vehicle);
}

void Vehicle::SetEnergy(float energy) {
    if (!std::isfinite(energy)) {
        return;
    }
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetFireValue{oid, {}, sim::FireValue::Energy, energy});
    }
}

float Vehicle::GetEnergy() const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    return (s && oid) ? s->fire().energy(oid) : 0.0f;
}

float Vehicle::GetMaxEnergy() const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    return (s && oid) ? s->fire().max_energy(oid) : 0.0f;
}

void Vehicle::SetMaxEnergy(float energy) {
    if (!std::isfinite(energy)) {
        return;
    }
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetFireValue{oid, {}, sim::FireValue::MaxEnergy, energy});
    }
}

bool Vehicle::IsSmoking() const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    return s && oid && s->fire().is_smoking(oid);
}

void Vehicle::SetSmoking(bool smoking) {
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetFireValue{oid, {}, sim::FireValue::Smoking, smoking ? 1.0f : 0.0f});
    }
}

void Vehicle::SetSmokeLevelDuration(float dur) {
    if (!std::isfinite(dur)) {
        return;
    }
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetFireValue{oid, {}, sim::FireValue::SmokeLevelDuration, dur});
    }
}

float Vehicle::GetSmokeLevelDuration() {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    return (s && oid) ? s->fire().smoke_level_duration(oid) : 0.0f;
}

FireObject Vehicle::GetFireObject() {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    if (!s || !oid) {
        return {};
    }
    sim::FireId fid = s->fire().own_fire(oid);
    if (!fid) {
        fid = s->fire().fire_child(oid, std::size_t{0});
    }
    return bridge::make_fire_object(fid);
}

bool Vehicle::IsDestroyed() const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    return s && oid && s->fire().destroyed(oid);
}

void Vehicle::Damage(float amount) {
    if (amount <= 0.0f || !std::isfinite(amount)) {
        return;
    }
    const sim::ObjectId oid = bridge::as_object(*this);
    sim::Simulation* s = bridge::simulation();
    if (!s || !oid) {
        return;
    }
    bridge::execute(sim::cmd::SetFireValue{oid, {}, sim::FireValue::DamageVehicle, amount});
}

// --- Person ------------------------------------------------------------------

Person::Person() = default;

Person::Person(const Actor* other) {
    if (bridge::valid_ptr(other) && other->oe_kind_ == bridge::kObject &&
        !bridge::is_other_kind(*other, sim::ObjectKind::Person)) {
        oe_id_ = other->oe_id_;
        oe_kind_ = other->oe_kind_;
    }
}

Person::Person(const GameObject* other) : Person(static_cast<const Actor*>(other)) {}

Person::~Person() = default;

bool Person::IsValid() const {
    return bridge::is_kind(*this, sim::ObjectKind::Person);
}

void Person::ReceiveEnergy(EnergyType type, float value, Actor*) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    if (!s || !oid || value <= 0.0f || !std::isfinite(value)) {
        return;
    }
    if (type == ENERGYTYPE_FIRE) {
        bridge::execute(sim::cmd::ReceivePersonEnergy{oid, false, value});
    } else if (type == ENERGYTYPE_WATER || type == ENERGYTYPE_WATER_FROM_OUSIDE ||
               type == ENERGYTYPE_WATER_FROM_INSIDE) {
        bridge::execute(sim::cmd::ReceivePersonEnergy{oid, true, value});
    } else {
        // Other energy hurts (persons.cpp: health, then injured).
        bridge::execute(sim::cmd::HurtPerson{oid, sim::InjuryReason::Energy, value});
    }
}

void Person::PushIgnoreEnergy() {
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetFireValue{oid, {}, sim::FireValue::IgnoreEnergy, 1.0f});
    }
}

void Person::PopIgnoreEnergy() {
    if (const sim::ObjectId oid = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetFireValue{oid, {}, sim::FireValue::IgnoreEnergy, -1.0f});
    }
}

// --- OpenHouse ---------------------------------------------------------------

OpenHouse::OpenHouse() = default;

OpenHouse::OpenHouse(const Actor* other) {
    if (bridge::valid_ptr(other) && other->oe_kind_ == bridge::kObject &&
        !bridge::is_other_kind(*other, sim::ObjectKind::OpenHouse)) {
        oe_id_ = other->oe_id_;
        oe_kind_ = other->oe_kind_;
    }
}

OpenHouse::OpenHouse(const GameObject* other) : OpenHouse(static_cast<const Actor*>(other)) {}

OpenHouse::~OpenHouse() = default;

bool OpenHouse::IsValid() const {
    return bridge::is_kind(*this, sim::ObjectKind::OpenHouse);
}

bool OpenHouse::GetInhouseFires(FireObjectList& list) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId oid = bridge::as_object(*this);
    std::vector<bridge::HandleItem> items;
    if (s && oid) {
        const std::size_t n = s->fire().num_fire_children(oid);
        for (std::size_t i = 0; i < n; ++i) {
            const sim::FireId fid = s->fire().fire_child(oid, i);
            if (const auto info = s->fire().fire(fid); info && info->inside) {
                items.push_back({bridge::kFire, fid.value});
            }
        }
    }
    const bool any = !items.empty();
    std::tie(list.oe_list_id_, list.oe_list_gen_) = bridge::alloc_list(std::move(items));
    return any;
}

// --- Game --------------------------------------------------------------------

namespace Game {

void ExtinguishAllFires() {
    bridge::execute(sim::cmd::ExtinguishAll{});
}

} // namespace Game

} // namespace oe::legacy_api
