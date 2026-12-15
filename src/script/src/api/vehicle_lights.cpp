// Vehicle and traffic lights (Stage S5): beacons, headlights, brake lights, special lights,
// blinkers, traffic lights, the work light and the searchlight. State lives in
// sim::World::lights(); every change goes through sim::cmd::SetLight (or the LightOn action).
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <cstdint>

namespace oe::legacy_api {
namespace {

sim::ObjectId object_id(const Actor& a) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    return s && id && s->world().exists(id) ? id : sim::kNoObject;
}

void set_light(const Actor& a, sim::LightKind kind, int value) {
    if (const sim::ObjectId id = object_id(a)) {
        bridge::execute(sim::cmd::SetLight{id, kind, static_cast<std::uint32_t>(value)});
    }
}

const sim::LightState* lights_of(const Actor& a) {
    const sim::ObjectId id = object_id(a);
    return id ? &bridge::simulation()->world().lights(id) : nullptr;
}

} // namespace

// **likely**: applies to the lights with this id of the object and its attached parts.
void GameObject::SetLightEnabled(int id, bool enabled) {
    if (const sim::ObjectId object = object_id(*this); object && id >= 0) {
        bridge::execute(sim::cmd::SetLightEnabled{object, static_cast<std::uint32_t>(id), enabled});
    }
}

void GameObject::EnableBlueLights(bool on) { set_light(*this, sim::LightKind::Blue, on); }

bool GameObject::IsBlueLightEnabled() const {
    const sim::LightState* l = lights_of(*this);
    return l && l->blue;
}

void GameObject::EnableHeadLights(bool on) { set_light(*this, sim::LightKind::Head, on); }

void GameObject::EnableBrakeLights(bool on) { set_light(*this, sim::LightKind::Brake, on); }

// The API spells it "Break"; **likely** the same lights as EnableBrakeLights.
void GameObject::EnableBreakLights(bool on) { set_light(*this, sim::LightKind::Brake, on); }

bool GameObject::IsBrakeLightEnabled() const {
    const sim::LightState* l = lights_of(*this);
    return l && l->brake;
}

void GameObject::EnableSpecialLights(bool on) { set_light(*this, sim::LightKind::Special, on); }

bool GameObject::IsSpecialLightEnabled() const {
    const sim::LightState* l = lights_of(*this);
    return l && l->special;
}

// **likely**: a value outside the enum switches the blinker off.
void GameObject::EnableBlinker(BlinkerLightType type) {
    const int v = static_cast<int>(type);
    set_light(*this, sim::LightKind::Blinker, v >= BLT_NONE && v <= BLT_BOTH ? v : 0);
}

BlinkerLightType GameObject::GetBlinkerStatus() const {
    const sim::LightState* l = lights_of(*this);
    return static_cast<BlinkerLightType>(l ? l->blinker : 0);
}

// **likely**: TLT_NONE switches the traffic light off (dark).
void GameObject::EnableTrafficLight(TrafficLightType type) {
    const int v = static_cast<int>(type);
    set_light(*this, sim::LightKind::TrafficLight, v >= TLT_NONE && v <= TLT_RED ? v : 0);
}

// **likely**: switches the work light (and a helicopter's searchlight) when the action's turn comes.
void GameObject::PushActionLightOn(ActionInsertMode mode, bool on) {
    if (const sim::ObjectId id = object_id(*this)) {
        bridge::execute(sim::cmd::LightOnAction{id, on, bridge::insert_mode(mode)});
    }
}

bool Vehicle::IsLightOn() const {
    const sim::LightState* l = lights_of(*this);
    return l && l->work;
}

bool Vehicle::IsSearchlightOn() const {
    const sim::LightState* l = lights_of(*this);
    return l && l->searchlight;
}

} // namespace oe::legacy_api
