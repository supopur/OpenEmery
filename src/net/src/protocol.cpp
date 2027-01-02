#include "oe/net/protocol.hpp"

#include "fields.hpp"

namespace oe::net {

namespace wire {

template <class A> LobbyAction enum_max(A&, LobbyAction) {
    return LobbyAction::Start;
}
template <class A> void fields(A& a, LobbyRequest& m) {
    a(m.action, m.target, m.text, m.team_revision);
}
template <class A> void fields(A& a, Hello& m) {
    a(m.protocol, m.name, m.lobby);
}
// The command in the simulation's own encoding.
inline void fields(Writer& w, SendCommand& m) {
    w(m.as_game);
    sim::encode(m.message, w.raw());
}
inline void fields(Reader& r, SendCommand& m) {
    r(m.as_game);
    auto message = sim::decode(r.raw());
    if (!message) {
        r.fail("bad command");
        return;
    }
    m.message = std::move(*message);
}
template <class A> void fields(A& a, Click& c) {
    a(c.target, c.position, c.scenery, c.floor, c.behind, c.door);
}
template <class A> void fields(A& a, Order& m) {
    a(m.units, m.command, m.click, m.on_self, m.keys);
}
template <class A> void fields(A& a, Disembark& m) {
    a(m.vehicle, m.person);
}
template <class A> void fields(A& a, RequestCommandBar& m) {
    a(m.units, m.keys);
}
template <class A> void fields(A& a, RequestPointer& m) {
    a(m.units, m.command, m.click, m.keys);
}
template <class A> void fields(A& a, PickCommand& m) {
    a(m.name);
}
template <class A> void fields(A& a, CallUnit& m) {
    a(m.unit, m.service, m.free, m.to_target, m.target, m.crew_chosen, m.crew);
}
template <class A> ControlKind enum_max(A&, ControlKind) {
    return ControlKind::TimeScale;
}
template <class A> void fields(A& a, Control& m) {
    a(m.kind, m.value);
}
template <class A> void fields(A& a, Watch& m) {
    a(m.object);
}
template <class A> void fields(A&, RequestFireParams&) {}
template <class A> void fields(A& a, SpawnSquad& m) {
    a(m.centre, m.searchlight, m.hose_demo, m.fight_demo, m.fight_cop);
}
template <class A> void fields(A& a, StartCallout& m) {
    a(m.id);
}
template <class A> void fields(A& a, RequestDetails& m) {
    a(m.objects);
}
template <class A> void fields(A& a, sim::MouseButtons& m) {
    a(m.left, m.right, m.middle);
}
template <class A> void fields(A& a, NavigatorReport& m) {
    a(m.window_open, m.fire_window_open, m.selected_vehicle, m.ambulance_window_open, m.answered_notice, m.accepted,
      m.objectives_open, m.equipment_open, m.targeting, m.crew_count, m.ticker_open, m.mouse_x, m.mouse_y,
      m.finished_screen, m.jump_to_entry, m.police_window_open, m.technical_window_open);
}
template <class A> void fields(A& a, RequestTargets& m) {
    a(m.serial, m.units, m.command, m.centre, m.radius, m.keys);
}

template <class A> void fields(A& a, RequestPathDebug& m) {
    a(m.object, m.have, m.polygons);
}
template <class A> sim::PathPlanner enum_max(A&, sim::PathPlanner) {
    return sim::PathPlanner::Escape;
}
template <class A> void fields(A& a, sim::PathPlan& p) {
    a(p.serial, p.tick, p.planner, p.ok, p.from, p.target, p.log, p.explored, p.explored_total, p.raw, p.route,
      p.milliseconds);
}
template <class A> void fields(A& a, sim::PathBox& b) {
    a(b.id, b.position, b.heading, b.length, b.width, b.height);
}
template <class A> void fields(A& a, sim::NavMesh::DebugTriangle& t) {
    a(t.a, t.b, t.c, t.area, t.passable);
}
template <class A> void fields(A& a, sim::PathLive& l) {
    a(l.exists, l.vehicle, l.position, l.heading, l.speed, l.length, l.width, l.radius, l.next, l.route);
    a(l.blocker, l.gap, l.lane_offset, l.blocked_time, l.jam_time, l.overtake_time, l.reverse_time,
      l.ghost_time, l.phasing, l.backing, l.queued, l.cell_size, l.blocked_cells, l.others,
      l.obstacles);
    a(l.lane_target, l.lane_free, l.stall_time, l.recovery_delay, l.yield_time, l.gear, l.action, l.chasing,
      l.forward_refused, l.back_refused, l.forward_by, l.back_by, l.polygons);
}
template <class A> void fields(A& a, PathDebug& m) {
    a(m.object, m.live, m.plans);
}

template <class A> void fields(A& a, Callout& c) {
    a(c.id, c.service, c.name);
}
template <class A> void fields(A& a, FirePoint& p) {
    a(p.fire, p.position, p.inner_radius);
}
template <class A> void fields(A& a, Burnable& b) {
    a(b.object, b.kind, b.moves, b.position, b.radius, b.radius_xy, b.fires);
}
template <class A> void fields(A& a, Welcome& m) {
    a(m.protocol, m.player, m.host, m.tick_rate, m.map, m.notes, m.callouts, m.burnables, m.teams, m.original_fire);
}
template <class A> void fields(A& a, LobbyRoster& m) {
    a(m.names, m.start, m.challenge, m.seat, m.ready, m.chat, m.teams, m.team_revision);
}
template <class A> void fields(A& a, Refused& m) {
    a(m.reason);
}
template <class A> void fields(A& a, CameraMarker& m) {
    a(m.player, m.name, m.eye, m.forward, m.up);
}
template <class A> void fields(A& a, State& m) {
    a(m.full, m.paused, m.time_scale, m.stats, m.payload, m.cameras);
}
template <class A> void fields(A& a, LaunchArea& area) {
    a(area.centre, area.target, area.radius);
}
template <class A> void fields(A& a, CommandBar& m) {
    a(m.units, m.buttons, m.passengers, m.transports, m.launch_areas);
}
template <class A> void fields(A& a, Pointer& m) {
    a(m.target, m.cursor, m.valid, m.label);
}
template <class A> void fields(A& a, OrderDone& m) {
    a(m.deselect, m.drop_current, m.activate, m.left_click, m.selection);
}
template <class A> void fields(A& a, SquadSpawned& m) {
    a(m.labels);
}

// The simulation's structs in ObjectDetails.
template <class A> void fields(A& a, sim::ObjectCommand& c) {
    a(c.name, c.enabled);
}
template <class A> void fields(A& a, sim::Action& x) {
    a(x.type, x.target, x.other, x.subject, x.value, x.fire, x.agent, x.mode, x.path, x.land, x.started,
      x.tries, x.command, x.child_id, x.has_pos, x.check_target, x.timer, x.power, x.radius, x.phase,
      x.rounds);
}
template <class A> void fields(A& a, sim::PersonState& p) {
    a(p.id, p.health, p.max_health, p.life, p.max_life, p.injured_drain, p.contamination_drain,
      p.medical_gain, p.resistance, p.reason, p.role, p.contamination, p.injured, p.dead, p.classified,
      p.gangster_symbol_disabled, p.stable, p.keep_alive, p.paramedic_team, p.rescue_dog, p.blood_puddle,
      p.bleeding);
    a(p.upgrade_level, p.auto_heal_distance, p.healer, p.treated_tick, p.carried_by, p.carrying, p.led_by,
      p.leading, p.arrested, p.fire_condition, p.squad_type, p.behaviour, p.fleeing, p.flee_panic,
      p.flee_on_path, p.never_resort, p.resorting, p.civils_fleeing, p.civils_flee_range);
    a(p.flee_from, p.flee_range, p.flee_tries, p.flee_retry, p.hunted, p.escape_path, p.standard_path, p.vest,
      p.vest_from_resistance);
    a(p.arrest_by, p.resist_chance, p.resist_modes, p.next_outcome, p.gave_up, p.beaten_by);
}
template <class A> void fields(A& a, ObjectDetails& d) {
    a(d.id, d.exists, d.kind, d.name, d.prototype, d.position, d.rotation, d.flags, d.owner, d.user_data,
      d.raw_commands);
    a(d.has_mover, d.heading, d.speed, d.max_speed, d.response, d.actions, d.route_next, d.route_size,
      d.equipment, d.vehicle, d.house, d.linked, d.pulling, d.loaded_on, d.enclosed_person, d.passengers,
      d.max_passengers, d.transports, d.max_transports, d.carried_objects, d.waggons);
    a(d.has_person, d.person, d.energy, d.max_energy);
    a(d.has_unit_proto, d.unit_type, d.proto_passengers, d.proto_transports, d.door_count, d.equip_doors,
      d.person_doors, d.special_doors, d.connector_count, d.carries, d.hydrant);
}
template <class A> void fields(A& a, Details& m) {
    a(m.objects);
}
template <class A> void fields(A& a, Targets& m) {
    a(m.serial, m.command, m.objects);
}
template <class A> void fields(A& a, ScriptLog& m) {
    a(m.text);
}

} // namespace wire

namespace {

template <class Variant> Bytes encode_message(const Variant& message) {
    Bytes out;
    wire::Writer w(out);
    w.u8(static_cast<std::uint8_t>(message.index()));
    std::visit([&w](const auto& m) { w(m); }, message);
    return out;
}

template <class Variant, std::size_t I = 0>
void read_alternative(wire::Reader& r, std::size_t index, Variant& out) {
    if constexpr (I < std::variant_size_v<Variant>) {
        if (index == I) {
            r(out.template emplace<I>());
        } else {
            read_alternative<Variant, I + 1>(r, index, out);
        }
    } else {
        r.fail("unknown message");
    }
}

template <class Variant> Result<Variant> decode_message(ByteView data, bool finite) {
    ByteReader in(data);
    wire::Reader r(in, finite);
    Variant out;
    read_alternative<Variant>(r, r.u8(), out);
    if (!r.ok()) {
        return make_error(std::string("message: ") + r.error());
    }
    if (!in.at_end()) {
        return make_error("message: bytes left over");
    }
    return out;
}

} // namespace

Bytes encode(const ClientMessage& message) {
    return encode_message(message);
}
Bytes encode(const ServerMessage& message) {
    return encode_message(message);
}
Result<ClientMessage> decode_client(ByteView data) {
    return decode_message<ClientMessage>(data, true);
}
Result<ServerMessage> decode_server(ByteView data) {
    return decode_message<ServerMessage>(data, false);
}

} // namespace oe::net
