#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/sim/water_air.hpp"
#include "oe/model/vehicle_type.hpp"
#include "command_checks.hpp"
#include "vehicle_math.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace oe::sim {

void Simulation::hide_actor(ObjectId id, bool hidden) {
    if (hidden) hidden_actors_.insert(id);
    else hidden_actors_.erase(id);
    refresh_visibility(id);
}

void Simulation::refresh_visibility(ObjectId id) {
    const auto slot = world_.slot(id);
    if (slot == World::kNoSlot) return;
    const bool hidden = hidden_actors_.contains(id) || (object_flags(id) & kObjectHidden);
    if (!hidden) {
        const auto* mover = world_.mover(id);
        if (mover && (mover->vehicle || mover->loaded_on)) return;
        if (mover && !mover->actions.empty()) {
            const auto& a = mover->actions.front();
            if (a.type == Action::Type::WaterAir && a.mode == static_cast<std::uint8_t>(WaterAirKind::Dive) &&
                a.phase == kDiveSubmerged) return;
        }
    }
    const auto flags = world_.flags(slot);
    world_.set_flags(slot, hidden ? flags | kHidden : flags & ~kHidden);
    set_in_pathfinder(id, !hidden);
    if (setup_.freeplay && !hidden && (flags & kHidden)) {
        if (auto fires = freeplay_.pending_fires.extract(id); !fires.empty()) {
            for (const auto fire : fires.mapped()) {
                apply(CommandMessage{kSystemPlayer, cmd::Ignite{id, fire}});
            }
        }
        if (const auto* p = persons_.find(id); p && p->injured) {
            freeplay_.casualty_placements.try_emplace(id, false);
        } else if (const auto* car = world_.mover(id); car && car->ground_vehicle() && car->collides) {
            // A script can reveal the wreck one tick after the victims. Only
            // reconsider people under it; the final wreck flags are checked later.
            const auto at = world_.position(slot);
            const auto body = footprint(world_, *car, at, 150);
            const float reach = std::hypot(body.half_length, body.half_width) + 60;
            world_.spatial().for_box(SpatialGroup::Person, at.x - reach, at.y - reach, at.x + reach,
                                     at.y + reach, [&](const SpatialIndex::Entry& e) {
                const auto person = world_.id(e.slot);
                const auto* patient = persons_.find(person);
                if (!patient || !patient->injured) return;
                const auto pos = world_.position(e.slot);
                const auto* m = world_.mover(person);
                if (!m || pos.z >= body.z_max || pos.z + 60 <= body.z_min) return;
                const auto f = footprint_of(m, e.slot, pos, m->heading);
                if (overlaps(body, {pos.x, pos.y, f.half_length, f.half_width, m->heading, pos.z,
                                    pos.z + 60, person}))
                    freeplay_.casualty_placements.try_emplace(person, false);
            });
        }
    }
    if (hidden) {
        if (world_.lights(id).blue)
            world_.events().raise({"ResponseInterrupted", id, {}, 0, 0, 0.0f, {}, 0});
        deselect_all(slot);
        if (!(flags & kHidden)) stop_attached_loops(id);
    }
}

bool Simulation::apply_object_controls(const CommandMessage& msg) {
    using Commands = CommandSet<
        cmd::SetPosition, cmd::SetHeading, cmd::SetRotation, cmd::SetMaxSpeed, cmd::SetHidden,
        cmd::SetCameraLimit, cmd::SetCamera, cmd::ReportCamera, cmd::ShowHide, cmd::SetSelected,
        cmd::SetSelectable, cmd::SetObjectsSelectable, cmd::SetFirePosition, cmd::SetCommandable,
        cmd::AssignCommand, cmd::RemoveCommand, cmd::EnableCommand, cmd::DisableAllCommands>;
    const CommandChecks checks{*this, msg};
    return Commands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, cmd::SetPosition>) {
                if (checks.check(c.object)) {
                    Mover& m = world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    m.route.clear();
                    m.next = 0;
                    if (!m.actions.empty()) {
                        m.actions.front().started = false;
                    }
                    if (world_.position(m.slot) != c.position) {
                        for (auto& pad : jumppads_) {
                            if (pad.object == c.object) pad.house = {};
                        }
                    }
                    world_.set_position(m.slot, c.position);
                    // Aircraft flags used by boarding, crew exit and snapshots follow the new height
                    // at once. Helicopters share the airplane mover class.
                    if (m.params.mover_class == MoverClass::Airplane) {
                        const auto role = vehicle_type(c.object);
                        const bool helicopter =
                            is_service_helicopter(role) || role == model::vehicle_type::kTvHeli;
                        const bool airborne =
                            c.position.z > landing_height(c.position) + (helicopter ? kHeliGroundClearance : 1.f);
                        if (airborne != m.airborne) {
                            m.airborne = airborne;
                            const auto flags = world_.flags(m.slot);
                            world_.set_flags(m.slot, airborne ? flags | kAirborne : flags & ~kAirborne);
                        }
                    }
                    m.staged_in_building = false;
                    // Scripts can stage a suspect at the exact origin of the closed
                    // building identified by their user data. Keep script access but
                    // exclude the actor from play until their next real placement.
                    const auto ref = world_.user_data(m.slot);
                    const auto* person = persons_.find(c.object);
                    if (ref > 0 && !m.house && person && person->role == PersonRole::Gangster &&
                        !person->dead && !person->injured && !person->arrested) {
                        const auto house = world_.slot(ObjectId{static_cast<std::uint32_t>(ref)});
                        if (house != World::kNoSlot && world_.kind(house) == ObjectKind::House &&
                            world_.position(house) == c.position) {
                            m.staged_in_building = true;
                            world_.set_flags(m.slot, world_.flags(m.slot) | kUnplaced);
                            return true;
                        }
                    }
                    move_walk_obstacle(c.object);
                    fire_.relocate(world_, c.object);
                    if (world_.flags(m.slot) & kUnplaced) {
                        if (msg.issuer == kSystemPlayer && m.ground_vehicle()) {
                            newly_placed_vehicles_.insert(c.object.value);
                        }
                        if (setup_.freeplay && person && person->injured)
                            freeplay_.casualty_placements.try_emplace(c.object, false);
                        world_.set_flags(m.slot, world_.flags(m.slot) & ~kUnplaced);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetHeading>) {
                if (checks.check(c.object)) {
                    Mover& m = world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    m.heading = wrap_angle(c.heading);
                    world_.set_rotation(m.slot, rotation_z(m.heading));
                    move_walk_obstacle(c.object);
                    world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetRotation>) {
                if (checks.system_only() && checks.check(c.object)) {
                    const std::uint32_t s = world_.slot(c.object);
                    const Mat3 r{{{{c.row0.x, c.row0.y, c.row0.z},
                                   {c.row1.x, c.row1.y, c.row1.z},
                                   {c.row2.x, c.row2.y, c.row2.z}}}};
                    world_.set_rotation(s, r);
                    move_walk_obstacle(c.object);
                    const bool upright = r.m[2][2] > 0.999f;
                    world_.set_flags(s, upright ? world_.flags(s) | kUpright : world_.flags(s) & ~kUpright);
                    if (Mover* m = world_.mover(c.object)) {
                        m->heading = heading_of(r);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetMaxSpeed>) {
                if (checks.check_mover(c.object)) {
                    Mover* m = world_.mover(c.object);
                    if (world_.kind(m->slot) == ObjectKind::Person) {
                        // The walker stores the walking pace. SetSpeed supplies the running
                        // pace before gait, equipment and pulling modifiers.
                        m->params.max_speed = std::max(0.0f, c.speed) * 0.5f;
                    } else {
                        m->params.max_speed = c.speed > 0 ? c.speed : m->default_max_speed;
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetHidden>) {
                if (checks.check(c.object)) {
                    hide_actor(c.object, c.hidden);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetCameraLimit>) {
                if (checks.system_only() && std::isfinite(c.z) && c.z >= 0) {
                    (c.upper ? camera_max_z_ : camera_min_z_) = c.z;
                }
            } else if constexpr (std::is_same_v<T, cmd::SetCamera>) {
                if (checks.system_only() && std::isfinite(c.eye.x) && std::isfinite(c.eye.y) && std::isfinite(c.eye.z)) {
                    const auto jump = [&](PlayerView& v) {
                        release_script_camera(v); // put somewhere: no follow or turn goes on
                        v.jump_eye = v.eye = c.eye;
                        ++v.jumps;
                    };
                    // The player a script answers, or everybody (a mission's camera).
                    if (script_player_ != kNoPlayer) {
                        jump(edit_view(script_player_));
                    } else {
                        jump(default_view_);
                        for (auto& [player, v] : views_) {
                            jump(v);
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::ReportCamera>) {
                PlayerView& v = edit_view(player_of(msg.issuer));
                v.eye = c.eye;
                v.forward = c.forward;
                v.up = c.up;
                v.reported = true;
            } else if constexpr (std::is_same_v<T, cmd::ShowHide>) {
                // Any object, as for DeleteOwner: scripts hide helpers and new units.
                if (checks.check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = make_action(Action::Type::ShowHide);
                    a.value = c.hidden ? 1.0f : 0.0f;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetSelected>) {
                // Selection includes inspection. Orders check control separately.
                const std::uint32_t slot = world_.slot(c.object);
                if (slot == World::kNoSlot) {
                    checks.reject("no such object");
                } else if (c.selected) {
                    if (selectable_by(msg.issuer == kSystemPlayer ? kSystemPlayer : player_of(msg.issuer),
                                      c.object)) {
                        const PlayerId p = player_of(msg.issuer);
                        if (msg.issuer != kSystemPlayer && mission_running() && !is_selected(c.object, p)) {
                            MissionCall call;
                            call.kind = MissionCall::Kind::UnitSelected;
                            call.player = p;
                            call.object = c.object;
                            if (call_mission(call) || !world_.exists(c.object)) return true;
                        }
                        set_selected(world_.slot(c.object), p, true);
                        world_.events().raise(
                            {"Selected", c.object, {}, static_cast<std::int32_t>(p.value), 0, 0.0f, {}, 0});
                    }
                } else if (msg.issuer == kSystemPlayer && script_player_ == kNoPlayer) {
                    const bool was = is_selected(c.object, kNoPlayer);
                    deselect_all(slot); // the game's own scripts: nobody keeps it
                    if (was) {
                        world_.events().raise({"Deselected", c.object, {}, 0, 0, 0.0f, {}, 0});
                    }
                } else {
                    const PlayerId p = player_of(msg.issuer);
                    const bool was = is_selected(c.object, p);
                    set_selected(slot, p, false);
                    if (was) {
                        world_.events().raise({"Deselected", c.object, {}, static_cast<std::int32_t>(p.value),
                                               0, 0.0f, {}, 0});
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetSelectable>) {
                if (checks.system_only() && checks.check(c.object)) {
                    const std::uint32_t s = world_.slot(c.object);
                    const std::uint32_t f = world_.flags(s);
                    world_.set_flags(s, c.selectable ? f & ~kNotSelectable : f | kNotSelectable);
                    if (!c.selectable) {
                        deselect_all(s);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetObjectsSelectable>) {
                if (checks.system_only()) {
                    objects_selectable_ = c.selectable;
                }
            } else if constexpr (std::is_same_v<T, cmd::SetFirePosition>) {
                if (checks.system_only()) {
                    fire_.set_position(c.fire, c.position);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetCommandable>) {
                if (checks.system_only() && checks.check(c.object)) {
                    const std::uint32_t s = world_.slot(c.object);
                    const auto flags = world_.flags(s) | kCommandabilitySet;
                    world_.set_flags(s, c.commandable ? flags | kCommandable : flags & ~kCommandable);
                    if (!c.commandable && world_.kind(s) == ObjectKind::Vehicle && !(flags & kPublicSelection)) {
                        deselect_all(s); // players cannot select it (selectable_by)
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::AssignCommand>) {
                if (checks.system_only() && checks.check(c.object) && !c.name.empty()) {
                    const std::uint32_t s = world_.slot(c.object);
                    if (ObjectCommand* o = world_.find_command(s, c.name)) {
                        o->from_child = false;
                    } else {
                        world_.commands(s).push_back({c.name, true});
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::RemoveCommand>) {
                if (checks.system_only() && checks.check(c.object)) {
                    std::erase_if(world_.commands(world_.slot(c.object)),
                                  [&](const ObjectCommand& o) { return same_command_name(o.name, c.name); });
                }
            } else if constexpr (std::is_same_v<T, cmd::EnableCommand>) {
                if (checks.system_only() && checks.check(c.object)) {
                    if (ObjectCommand* o = world_.find_command(world_.slot(c.object), c.name)) {
                        o->enabled = c.enabled;
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::DisableAllCommands>) {
                if (checks.system_only() && checks.check(c.object)) {
                    for (ObjectCommand& o : world_.commands(world_.slot(c.object))) {
                        o.enabled = false;
                    }
                }
            }
            return true;
        },
        msg.command, false);
}

} // namespace oe::sim
