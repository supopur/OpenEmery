#pragma once
// How the types of the simulation go on the wire (oe/net/wire.hpp). Private to oe::net.

#include "oe/model/interface.hpp"
#include "oe/net/wire.hpp"
#include "oe/sim/commands.hpp"
#include "oe/sim/interface_state.hpp"
#include "oe/sim/snapshot.hpp"

#include <variant>

namespace oe::net::wire {

// The largest value of each enum sent: a new enumerator changes these.
template <class A> sim::ObjectKind enum_max(A&, sim::ObjectKind) {
    return sim::ObjectKind::Person;
}
template <class A> sim::Response enum_max(A&, sim::Response) {
    return sim::Response::LightsAndSiren;
}
template <class A> sim::Action::Type enum_max(A&, sim::Action::Type) {
    return sim::Action::Type::Custom;
}
template <class A> sim::HoseSize enum_max(A&, sim::HoseSize) {
    return sim::HoseSize::D;
}
template <class A> sim::PortDirection enum_max(A&, sim::PortDirection) {
    return sim::PortDirection::Reversible;
}
template <class A> sim::ThrowKind enum_max(A&, sim::ThrowKind) {
    return sim::ThrowKind::Molotov;
}
template <class A> sim::Agent enum_max(A&, sim::Agent) {
    return static_cast<sim::Agent>(sim::kAgentCount - 1);
}
template <class A> sim::ExtinguishMode enum_max(A&, sim::ExtinguishMode) {
    return sim::ExtinguishMode::Air;
}
template <class A> sim::InjuryCause enum_max(A&, sim::InjuryCause) {
    return sim::InjuryCause::Blast;
}
template <class A> sim::InjuryReason enum_max(A&, sim::InjuryReason) {
    return sim::InjuryReason::ContamBiological;
}
template <class A> sim::PersonRole enum_max(A&, sim::PersonRole) {
    return sim::PersonRole::Animal;
}
template <class A> sim::BurnStatus enum_max(A&, sim::BurnStatus) {
    return sim::BurnStatus::FullBurned;
}
template <class A> sim::MissionResult enum_max(A&, sim::MissionResult) {
    return sim::MissionResult::Failed;
}
template <class A> sim::MessageKind enum_max(A&, sim::MessageKind) {
    return sim::MessageKind::Video;
}
template <class A> sim::TaskState enum_max(A&, sim::TaskState) {
    return sim::TaskState::Failed;
}
template <class A> model::ScenePart::Kind enum_max(A&, model::ScenePart::Kind) {
    return model::ScenePart::Kind::Child;
}
template <class A> model::FireClass enum_max(A&, model::FireClass) {
    return static_cast<model::FireClass>(model::kFireClassCount - 1);
}
template <class A> model::FireCategory enum_max(A&, model::FireCategory) {
    return static_cast<model::FireCategory>(model::kFireCategoryCount - 1);
}

// --- Script interface ----------------------------------------------------------------

template <class A> model::WidgetKind enum_max(A&, model::WidgetKind) {
    return static_cast<model::WidgetKind>(model::kWidgetKindCount - 1);
}
template <class A> model::UiAnchor enum_max(A&, model::UiAnchor) {
    return static_cast<model::UiAnchor>(model::kUiAnchorCount - 1);
}
template <class A> sim::CalloutUrgency enum_max(A&, sim::CalloutUrgency) {
    return static_cast<sim::CalloutUrgency>(sim::kCalloutUrgencyCount - 1);
}
template <class A> void fields(A& a, sim::CalloutInfo& c) {
    a(c.id, c.title, c.place, c.reported, c.casualties, c.fires, c.urgency, c.revealed);
}
// --- Free play's fleet ---------------------------------------------------------------

template <class A> void fields(A& a, sim::FleetUnit& u) {
    a(u.unit, u.owned, u.deployed, u.buy_price, u.sell_price);
}
template <class A> void fields(A& a, sim::Fleet& f) {
    a(f.active, f.parking, f.units, f.unavailable);
}

template <class A> model::ConfigType enum_max(A&, model::ConfigType) {
    return static_cast<model::ConfigType>(model::kConfigTypeCount - 1);
}
template <class A> void fields(A& a, model::ConfigValue& v) {
    a(v.integer, v.number, v.text);
}
template <class A> void fields(A& a, model::ConfigSetting& s) {
    a(s.key, s.label, s.tooltip, s.mod, s.title, s.type, s.value, s.def, s.min_int, s.max_int, s.step_int,
      s.min_float, s.max_float, s.step_float, s.choices);
}
template <class A> void fields(A& a, model::ConfigList& c) {
    a(c.settings);
}
template <class A> void fields(A& a, model::WidgetItem& i) {
    a(i.text, i.tooltip, i.user);
}
template <class A> void fields(A& a, model::Widget& w) {
    a(w.id, w.parent, w.kind, w.anchor, w.x, w.y, w.width, w.height, w.rows, w.visible, w.enabled,
      w.checked, w.value, w.selected, w.text, w.tooltip, w.icon, w.items, w.pause, w.target, w.at_x, w.at_y,
      w.at_z, w.max_length, w.color);
}
template <class A> model::UiValueType enum_max(A&, model::UiValueType) {
    return static_cast<model::UiValueType>(model::kUiValueTypeCount - 1);
}
template <class A> void fields(A& a, model::UiField& f) {
    a(f.name, f.type, f.integer, f.number, f.text);
}
template <class A> void fields(A& a, model::UiRow& r) {
    a(r.id, r.document, r.table, r.row, r.fields);
}
template <class A> void fields(A& a, model::UiNote& n) {
    a(n.id, n.document, n.request, n.ok, n.name, n.text, n.value);
}
template <class A> void fields(A& a, model::KeyBinding& k) {
    a(k.action, k.key, k.label);
}

// --- Script data -------------------------------------------------------------------

template <class A> sim::DataScope enum_max(A&, sim::DataScope) {
    return static_cast<sim::DataScope>(sim::kDataScopeCount - 1);
}
template <class A> sim::DataType enum_max(A&, sim::DataType) {
    return static_cast<sim::DataType>(sim::kDataTypeCount - 1);
}
template <class A> void fields(A& a, sim::DataOwner& o) {
    a(o.scope, o.id);
}
// The type, then the member of that type (the others stay empty).
inline void fields(Writer& w, sim::DataValue& v) {
    w(v.type);
    switch (v.type) {
    case sim::DataType::Int: w(v.integer); break;
    case sim::DataType::Float: w(v.number); break;
    case sim::DataType::Bool: w(v.integer != 0); break;
    case sim::DataType::String: w(v.text); break;
    case sim::DataType::Vector: w(v.vector); break;
    case sim::DataType::Object: w(v.object); break;
    }
}
inline void fields(Reader& r, sim::DataValue& v) {
    v = sim::DataValue{};
    r(v.type);
    if (!r.ok()) {
        return;
    }
    switch (v.type) {
    case sim::DataType::Int: r(v.integer); break;
    case sim::DataType::Float: r(v.number); break;
    case sim::DataType::Bool: {
        bool b = false;
        r(b);
        v.integer = b ? 1 : 0;
        break;
    }
    case sim::DataType::String: r(v.text); break;
    case sim::DataType::Vector: r(v.vector); break;
    case sim::DataType::Object: r(v.object); break;
    }
}
template <class A> void fields(A& a, sim::DataEntry& e) {
    a(e.owner, e.key, e.value);
}
template <class A> void fields(A& a, sim::TagEntry& e) {
    a(e.object, e.tag);
}
template <class A> void fields(A& a, sim::TimerEntry& e) {
    a(e.id, e.object, e.due, e.interval, e.paused, e.callback);
}
template <class A> void fields(A& a, sim::EventSubEntry& e) {
    a(e.id, e.filter_object, e.event, e.callback, e.filter_tag);
}
template <class A> void fields(A& a, sim::RecentEventEntry& e) {
    a(e.seq, e.tick, e.object, e.user, e.event, e.text);
}
template <class A> void fields(A& a, sim::ActiveFreeplayEvent& e) {
    a(e.id, e.key, e.position, e.type, e.target, e.worth);
}
template <class A> void fields(A& a, sim::FreeplayTask& t) {
    a(t.id, t.type, t.key, t.started, t.points, t.state, t.position, t.target);
}
template <class A> model::PlacedKind enum_max(A&, model::PlacedKind) {
    return model::PlacedKind::Flames;
}
template <class A> void fields(A& a, sim::ScriptEffect& e) {
    a(e.id, e.kind, e.tinted, e.object, e.position, e.color, e.size, e.strength);
}
template <class A> void fields(A& a, model::LookOverride& o) {
    a(o.param, o.from, o.to, o.weight_from, o.weight_to, o.start, o.seconds);
}
template <class A> void fields(A& a, sim::WeatherState& w) {
    a(w.name, w.fog, w.fog_red, w.fog_green, w.fog_blue, w.rain, w.storm, w.storm_speed, w.flash,
      w.change_seconds, w.hail, w.flash_until);
}
template <class A> void fields(A& a, sim::WeatherValues& v) {
    a(v.rain, v.snow, v.storm, v.wind_x, v.wind_y);
}
template <class A> void fields(A& a, model::InterfaceParts& p) {
    a(p.hidden, p.groups);
}
template <class A> void fields(A& a, model::ScriptCamera& c) {
    a(c.move, c.restore, c.eye, c.forward, c.seconds, c.move_started, c.follow, c.offset, c.look_at, c.spin,
      c.spin_rate, c.spin_angle, c.spin_started, c.shake, c.shake_strength, c.shake_seconds, c.shake_started,
      c.shake_enabled, c.locks, c.inverted_wheel, c.cutscene, c.min_pitch, c.max_pitch);
}
template <class A> void fields(A& a, model::AmbientVolume& v) {
    a(v.name, v.by_file, v.volume);
}
template <class A> void fields(A& a, model::ScriptAudio& s) {
    a(s.soundtrack_started, s.soundtrack, s.music_level, s.ambient);
}
template <class A> void fields(A& a, sim::MissionObjective& o) {
    a(o.key, o.comment, o.hint, o.accomplished, o.failed);
}
template <class A> void fields(A& a, sim::MissionCountdown& c) {
    a(c.active, c.paused, c.remaining_seconds, c.tick_accum, c.color);
}
template <class A> void fields(A& a, sim::MissionStatus& s) {
    a(s.active, s.result, s.cutscene, s.black_bars, s.fail_reason, s.comment, s.rating);
}

// --- Events ----------------------------------------------------------------------

template <class A> void fields(A& a, sim::event::ActionFinished& e) {
    a(e.object, e.action, e.success, e.order);
}
template <class A> void fields(A& a, sim::event::CommandRejected& e) {
    a(e.issuer, e.command, e.reason);
}
template <class A> void fields(A& a, sim::event::Spawned& e) {
    a(e.object);
}
template <class A> void fields(A& a, sim::event::Removed& e) {
    a(e.object);
}
template <class A> void fields(A& a, sim::event::EnteredVehicle& e) {
    a(e.person, e.vehicle);
}
template <class A> void fields(A& a, sim::event::LeftVehicle& e) {
    a(e.person, e.vehicle);
}
template <class A> void fields(A& a, sim::event::Ignited& e) {
    a(e.fire, e.object);
}
template <class A> void fields(A& a, sim::event::Extinguished& e) {
    a(e.fire, e.object);
}
template <class A> void fields(A& a, sim::event::BurntOut& e) {
    a(e.fire, e.object);
}
template <class A> void fields(A& a, sim::event::BurnStatusChanged& e) {
    a(e.object, e.status);
}
template <class A> void fields(A& a, sim::event::RotorDust& e) {
    a(e.aircraft, e.position, e.time);
}
template <class A> void fields(A& a, sim::event::AirDrop& e) {
    a(e.position);
}
template <class A> void fields(A& a, sim::event::Exploded& e) {
    a(e.object, e.position, e.radius, e.force);
}
template <class A> void fields(A& a, sim::event::Collapsed& e) {
    a(e.object);
}
template <class A> void fields(A& a, sim::event::Flashover& e) {
    a(e.fire, e.object);
}
template <class A> void fields(A& a, sim::event::FlaredUp& e) {
    a(e.fire, e.object);
}
template <class A> void fields(A& a, sim::event::Destroyed& e) {
    a(e.object);
}
template <class A> void fields(A& a, sim::event::Endangered& e) {
    a(e.object, e.cause);
}
template <class A> void fields(A& a, sim::event::Injured& e) {
    a(e.object, e.cause);
}
template <class A> void fields(A& a, sim::event::PersonInjured& e) {
    a(e.object, e.reason);
}
template <class A> void fields(A& a, sim::event::PersonDied& e) {
    a(e.object, e.reason);
}
template <class A> void fields(A& a, sim::event::PersonTreated& e) {
    a(e.object, e.by);
}
template <class A> void fields(A& a, sim::event::ActionTag& e) {
    a(e.object, e.tag);
}
template <class A> void fields(A& a, sim::event::ShotFired& e) {
    a(e.shooter, e.target, e.hit, e.origin, e.impact, e.travel, e.hit_zone, e.weapon, e.pierced, e.pierce_point);
}
template <class A> void fields(A& a, sim::event::ThingThrown& e) {
    a(e.thrower, e.kind, e.point);
}
template <class A> void fields(A& a, sim::event::FistHit& e) {
    a(e.attacker, e.victim);
}
template <class A> void fields(A& a, sim::PoseState& p) {
    a(p.other, p.bits, p.mode, p.agent, p.phase, p.shots, p.blows, p.hits, p.throws, p.anim_serial);
}
template <class A> void fields(A& a, sim::event::PhysicsEvent& e) {
    a(e.object);
}
template <class A> void fields(A& a, sim::event::Contact& e) {
    a(e.a, e.b);
}
template <class A> void fields(A& a, sim::event::VehicleImpact& e) {
    a(e.vehicle, e.other, e.point, e.direction, e.delta_v, e.driving);
}
template <class A> void fields(A& a, sim::event::VehicleAtRest& e) {
    a(e.vehicle, e.settled, e.driving);
}
template <class A> void fields(A& a, sim::event::VehicleDebris& e) {
    a(e.vehicle, e.point, e.out, e.strength);
}

// Never sent (write_snapshot leaves it out); the variant still needs it.
template <class A> void fields(A& a, sim::event::DamageDone& e) {
    a(e.object, e.attacker, e.amount, e.cause, e.zone, e.continuous, e.point);
}

// An event: the index of the alternative, then its members.
inline void write_event(Writer& w, const sim::Event& event) {
    w.u8(static_cast<std::uint8_t>(event.index()));
    std::visit([&w](const auto& e) { w(e); }, event);
}
template <std::size_t I = 0> void read_alternative(Reader& r, std::size_t index, sim::Event& out) {
    if constexpr (I < std::variant_size_v<sim::Event>) {
        if (index == I) {
            r(out.emplace<I>());
        } else {
            read_alternative<I + 1>(r, index, out);
        }
    } else {
        r.fail("unknown event");
    }
}
inline void fields(Writer& w, sim::Event& e) {
    write_event(w, e);
}
inline void fields(Reader& r, sim::Event& e) {
    read_alternative(r, r.u8(), e);
}

// --- The snapshot's lists ----------------------------------------------------------

template <class A> void fields(A& a, sim::Snapshot::Spawned& s) {
    a(s.id, s.prototype, s.name, s.vehicle);
}
template <class A> void fields(A& a, model::BeaconControl& b) {
    a(b.beacon, b.has_angle, b.angle, b.has_sweep, b.sweep_min, b.sweep_max, b.has_rpm, b.rpm, b.frozen,
      b.frozen_at);
}
template <class A> void fields(A& a, sim::ObjectLights& l) {
    a(l.id, l.groups, l.since, l.disabled, l.on_groups, l.beacons, l.sync);
}
template <class A> void fields(A& a, sim::SearchlightState& s) {
    a(s.id, s.target);
}
template <class A> void fields(A& a, sim::VehicleSnow& v) {
    a(v.id, v.amount);
}
template <class A> void fields(A& a, sim::BloodState& b) {
    a(b.id, b.bleeding, b.puddle);
}
template <class A> void fields(A& a, sim::ContaminationState& c) {
    a(c.id, c.kinds);
}
template <class A> void fields(A& a, sim::DecontaminationState& d) {
    a(d.vehicle, d.left);
}
template <class A> void fields(A& a, sim::ParticleSwitch& p) {
    a(p.id, p.on);
}
template <class A> void fields(A& a, sim::Dent& d) {
    a(d.point, d.direction, d.depth);
}
template <class A> void fields(A& a, sim::VehicleDents& v) {
    a(v.id, v.dents);
}
template <class A> void fields(A& a, sim::RemovedPart& p) {
    a(p.name, p.kind, p.door, p.child, p.height, p.base_position, p.base_rotation, p.from_offset, p.to_offset,
      p.from_heading, p.to_heading, p.ground, p.start, p.seconds, p.lay, p.fall);
}
template <class A> void fields(A& a, sim::VehicleParts& v) {
    a(v.id, v.parts);
}
template <class A> void fields(A& a, sim::SceneActor& s) {
    a(s.id, s.clip, s.start);
}
template <class A> void fields(A& a, sim::DoorMotion& d) {
    a(d.attachment, d.start_pose, d.open, d.start, d.duration, d.hold);
}
template <class A> void fields(A& a, sim::JointPose& j) {
    a(j.channel, j.phase);
}
template <class A> void fields(A& a, sim::ChildTransform& t) {
    a(t.id, t.offset, t.rotation);
}
template <class A> void fields(A& a, sim::ChildStates& c) {
    a(c.id, c.on, c.off, c.doors, c.lift, c.joints, c.animation, c.started, c.offset, c.playing, c.transforms);
}
template <class A> void fields(A& a, sim::FireEmitter& e) {
    a(e.fire, e.object, e.position, e.size, e.intensity, e.smoke, e.heat_release, e.fire_class, e.category,
      e.inside, e.effect_index, e.large);
}
template <class A> void fields(A& a, sim::BurnAmount& b) {
    a(b.object, b.amount, b.status);
}
template <class A> void fields(A& a, sim::IgnitionProgress& p) {
    a(p.fire, p.object, p.position, p.dose);
}
template <class A> void fields(A& a, sim::HoseLook& l) {
    a(l.width, l.spacing, l.samples, l.sides, l.curve, l.flat_height);
}
template <class A> void fields(A& a, sim::HoseSegmentLook& s) {
    a(s.width, s.round, s.sway, s.color);
}
template <class A> void fields(A& a, sim::Snapshot::HoseLine& h) {
    a(h.id, h.holder, h.source, h.connector, h.from, h.to, h.path, h.in_hand, h.size, h.color, h.look, h.segments,
      h.version);
}
template <class A> void fields(A& a, sim::WaterPort& p) {
    a(p.name, p.local, p.size, p.direction, p.open, p.pending, p.holder, p.flow, p.pressure);
}
template <class A> void fields(A& a, sim::WaterTank& t) {
    a(t.vehicle, t.attendant, t.capacity, t.litres, t.foam_capacity, t.foam, t.rated_flow, t.pressure,
      t.flow, t.station, t.ports);
}
template <class A> void fields(A& a, sim::ScriptSound& s) {
    a(s.id, s.path, s.position, s.object, s.positional, s.loop, s.volume, s.length, s.start_tick);
}
template <class A> void fields(A& a, sim::NumberedEvent& n) {
    a(n.seq, n.event);
}
template <class A> void fields(A& a, sim::AgentJet& j) {
    a(j.source, j.nozzle, j.target, j.agent, j.mode, j.flow, j.hits_fire, j.cone_degrees, j.extinguisher,
      j.start_width, j.end_width);
}
template <class A> void fields(A& a, sim::FireStats& s) {
    a(s.ms, s.spread_ms, s.objects_ms, s.fires, s.active, s.burning, s.spread_pairs);
}
template <class A> void fields(A& a, sim::TickStats& s) {
    a(s.total_ms, s.commands_ms, s.movement_ms, s.planning_ms, s.fire_ms, s.physics_ms, s.bodies, s.commands,
      s.moving, s.routes_planned, s.traffic_spawned, s.traffic_arrived, s.traffic_stuck,
      s.timers_ms, s.mission_ms, s.lod_ms, s.combat_ms, s.step_ms, s.carry_ms, s.equipment_ms, s.traffic_ms,
      s.persons_ms, s.behaviour_ms, s.sound_ms, s.events_ms, s.fire_ms_unused);
}
template <class A> void fields(A& a, sim::TextMessage& m) {
    a(m.seq, m.kind, m.object, m.text, m.duration, m.color);
}
template <class A> void fields(A& a, sim::FireSystem::FireInfo& f) {
    a(f.id, f.object, f.name, f.position, f.fire_class, f.declared_class, f.category, f.material,
      f.heat_release, f.peak, f.fuel, f.fuel_mj, f.start_fuel_mj, f.ignition_dose, f.ignition_energy,
      f.residual_heat, f.temperature, f.max_temperature, f.intensity, f.smoke, f.inner_radius, f.outer_radius,
      f.burning, f.burnt_out, f.inside, f.active, f.live);
}
template <class A> void fields(A& a, sim::CommandButton& b) {
    a(b.name, b.icon, b.label, b.enabled, b.possible, b.self_execute, b.equipment, b.left_click);
}

} // namespace oe::net::wire
