#include "oe/sim/simulation.hpp"
#include "oe/sim/treatment.hpp"
#include "simulation_animation.hpp"
#include "simulation_names.hpp"
#include "command_checks.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>

namespace oe::sim {

using detail::lower_ascii;

namespace {

// Switches a sidecar group on or off (kept sorted); "" off: all. False: too many on.
bool set_light_group(LightState& l, const std::string& group, bool on) {
    if (group.empty()) {
        l.groups_on.clear();
        return true;
    }
    if (on && traffic_advisor(group) != TrafficControl::None) {
        std::erase_if(l.groups_on, [](const auto& name) { return traffic_advisor(name) != TrafficControl::None; });
    }
    const auto it = std::lower_bound(l.groups_on.begin(), l.groups_on.end(), group);
    const bool there = it != l.groups_on.end() && *it == group;
    if (on && !there) {
        if (l.groups_on.size() >= kMaxGroupsOn) {
            return false;
        }
        l.groups_on.insert(it, group);
    } else if (!on && there) {
        l.groups_on.erase(it);
    }
    return true;
}

void change_beacon(model::BeaconControl& b, const cmd::SetBeacon& c, double now) {
    switch (c.op) {
    case BeaconOp::Angle:
        b.has_angle = true;
        b.angle = std::clamp(c.a, -360.0f, 360.0f);
        b.frozen = false;
        break;
    case BeaconOp::Sweep:
        b.has_sweep = true;
        b.sweep_min = std::clamp(std::min(c.a, c.b), -360.0f, 360.0f);
        b.sweep_max = std::clamp(std::max(c.a, c.b), -360.0f, 360.0f);
        b.has_angle = b.frozen = false;
        break;
    case BeaconOp::Speed:
        b.has_rpm = true;
        b.rpm = std::clamp(c.a, -1200.0f, 1200.0f);
        break;
    case BeaconOp::Freeze:
        if (!b.frozen) {
            b.frozen = true;
            b.frozen_at = now;
        }
        break;
    case BeaconOp::Unfreeze:
        b.frozen = false;
        b.has_angle = false;
        break;
    case BeaconOp::Reset: break;
    }
}

// A command for "" also applies to every beacon set by name, and Reset then forgets all. False:
// too many beacons set.
bool set_beacon(LightState& l, const cmd::SetBeacon& c, double now) {
    if (c.op == BeaconOp::Reset) {
        std::erase_if(l.beacons, [&](const model::BeaconControl& b) { return c.beacon.empty() || b.beacon == c.beacon; });
        return true;
    }
    auto it = std::lower_bound(l.beacons.begin(), l.beacons.end(), c.beacon,
                               [](const model::BeaconControl& b, const std::string& name) { return b.beacon < name; });
    if (it == l.beacons.end() || it->beacon != c.beacon) {
        if (l.beacons.size() >= kMaxBeaconControls) {
            return false;
        }
        // A beacon set by name starts from what was said for all of them.
        model::BeaconControl fresh;
        if (!l.beacons.empty() && l.beacons.front().beacon.empty()) {
            fresh = l.beacons.front();
        }
        fresh.beacon = c.beacon;
        it = l.beacons.insert(it, std::move(fresh));
    }
    if (c.beacon.empty()) {
        for (model::BeaconControl& b : l.beacons) {
            change_beacon(b, c, now);
        }
    } else {
        change_beacon(*it, c, now);
    }
    return true;
}

} // namespace

bool Simulation::apply_visual_orders(const CommandMessage& msg) {
    using Commands = CommandSet<
        cmd::SetLight, cmd::SetLightEnabled, cmd::SetLightGroup, cmd::SetBeacon, cmd::SetLightSync,
        cmd::LightOnAction, cmd::SwitchAnim, cmd::SetObjectAnimation, cmd::SetChildEnabled,
        cmd::PlayDoorAnimation, cmd::PlaceInRightHand, cmd::SetChildTransform>;
    const CommandChecks checks{*this, msg};
    return Commands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, cmd::SetLight>) {
                if (!checks.check(c.object)) return true;
                const bool player_switch = c.kind == LightKind::Blue && c.value <= 1 &&
                                           world_.kind(world_.slot(c.object)) == ObjectKind::Vehicle;
                if (player_switch || checks.system_only()) {
                    LightState& l = world_.edit_lights(c.object);
                    const std::uint16_t before = l.groups();
                    // Blue lights on mean the vehicle is responding (emergency driving);
                    // off, normal driving. A siren (LightsAndSiren) stays as it is.
                    if (c.kind == LightKind::Blue && c.value <= 1) {
                        if (Mover* mv = world_.mover(c.object)) {
                            const Response active =
                                setup_.blue_lights_full_response ? Response::LightsAndSiren : Response::Lights;
                            if (c.value != 0 &&
                                (mv->response == Response::None ||
                                 (setup_.blue_lights_full_response && mv->response == Response::Lights))) {
                                mv->response = active;
                                mv->response_approached = false;
                            } else if (c.value == 0) {
                                if (mv->response != Response::None) {
                                    world_.events().raise({"ResponseInterrupted", c.object, {}, 0, 0, 0.0f, {}, 0});
                                }
                                mv->response = Response::None;
                                mv->response_approached = false;
                            }
                        }
                    }
                    const bool two_state = c.kind != LightKind::Blinker && c.kind != LightKind::TrafficLight;
                    if (c.value > (two_state ? 1u : 3u)) {
                        checks.reject("bad light value");
                    } else {
                        switch (c.kind) {
                        case LightKind::Blue: l.blue = c.value != 0; break;
                        case LightKind::Head:
                            l.head = c.value != 0;
                            l.head_controlled = true;
                            l.auto_head = false;
                            break;
                        case LightKind::Brake: l.brake = c.value != 0; break;
                        case LightKind::Special: {
                            l.special = c.value != 0;
                            // The game's searchlight commands switch a helicopter's special
                            // lights and ask IsSearchlightOn (**likely** one and the same).
                            const Mover* flyer = world_.mover(c.object);
                            if (flyer && flyer->params.mover_class == MoverClass::Airplane) {
                                l.searchlight = l.special;
                            }
                            break;
                        }
                        case LightKind::Blinker: l.blinker = static_cast<std::uint8_t>(c.value); break;
                        case LightKind::TrafficLight: l.traffic = static_cast<std::uint8_t>(c.value); break;
                        case LightKind::Work: l.work = c.value != 0; break;
                        case LightKind::Searchlight: l.searchlight = c.value != 0; break;
                        }
                        l.switched(before, tick_);
                        if (l.groups() != before) {
                            world_.events().raise(
                                {"LightChanged", c.object, {}, static_cast<std::int32_t>(c.kind), 0, 0.0f, {}, 0});
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetLightEnabled>) {
                if (checks.system_only() && checks.check(c.object)) {
                    LightState& l = world_.edit_lights(c.object);
                    const auto it = std::lower_bound(l.disabled.begin(), l.disabled.end(), c.light);
                    const bool off = it != l.disabled.end() && *it == c.light;
                    if (!c.enabled && !off) {
                        if (l.disabled.size() >= kMaxDisabledLights) {
                            checks.reject("too many lights switched off");
                        } else {
                            l.disabled.insert(it, c.light);
                        }
                    } else if (c.enabled && off) {
                        l.disabled.erase(it);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetLightGroup>) {
                if (checks.system_only() && checks.check(c.object)) {
                    if (c.group.size() > model::kMaxLightName || (c.group.empty() && c.on)) {
                        checks.reject("bad light group name");
                    } else if (!set_light_group(world_.edit_lights(c.object), c.group, c.on)) {
                        checks.reject("too many light groups on");
                    } else {
                        world_.events().raise({"LightChanged", c.object, {}, -1, c.on ? 1 : 0, 0.0f, c.group, 0});
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetBeacon>) {
                if (checks.system_only() && checks.check(c.object)) {
                    if (c.beacon.size() > model::kMaxLightName) {
                        checks.reject("bad beacon name");
                    } else if (!set_beacon(world_.edit_lights(c.object), c, static_cast<double>(tick_) * dt_)) {
                        checks.reject("too many beacons set");
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetLightSync>) {
                if (checks.system_only() && checks.check(c.object)) {
                    world_.edit_lights(c.object).sync = c.sync ? 2 : 1;
                }
            } else if constexpr (std::is_same_v<T, cmd::LightOnAction>) {
                if (checks.system_only() && checks.check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = make_action(Action::Type::LightOn);
                    a.value = c.on ? 1.0f : 0.0f;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::SwitchAnim>) {
                if (checks.check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = make_action(Action::Type::SwitchAnim);
                    a.path = animation_index(c.animation);
                    if (std::isfinite(c.duration) && c.duration >= 0) {
                        a.value = c.duration;
                        if (a.value == 0 && world_.kind(world_.slot(c.object)) == ObjectKind::Person) {
                            const auto& lengths = setup_.person_actions.clip_seconds;
                            if (const auto it = lengths.find(lower_ascii(c.animation)); it != lengths.end())
                                a.value = it->second;
                        }
                        a.mode = a.value > 0 ? 1 : 2; // temporary override or no known timeline
                    }
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetObjectAnimation>) {
                if (checks.check(c.object)) {
                    Mover* m = world_.mover(c.object);
                    if (m) m->rotor_animation = false;
                    if (c.op == cmd::AnimOp::SetTime) {
                        AnimState& st = world_.edit_anim_state(c.object);
                        if (std::isfinite(c.time) && !st.animation.empty()) {
                            st.started = time();
                            st.time = std::max(0.0f, c.time);
                            st.has_time = true;
                            st.playing = c.flag;
                        }
                    } else {
                        const auto& clip = c.op == cmd::AnimOp::Play ? c.animation : std::string{};
                        if (detail::start_object_animation(world_, setup_, c.object, clip, time())) {
                            set_in_pathfinder(c.object, !(world_.flags(world_.slot(c.object)) & kHidden));
                        }
                        if (m) {
                            m->animation = animation_index(clip);
                            ++m->anim_serial;
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetChildTransform>) {
                if (!checks.system_only() || !checks.check(c.object))
                    return true;
                const auto valid = [](Vec3 v) {
                    return std::abs(v.x) <= 100000 && std::abs(v.y) <= 100000 && std::abs(v.z) <= 100000;
                };
                if (!valid(c.offset) || !valid(c.rotation)) {
                    checks.reject("invalid child transform");
                    return true;
                }
                const auto key = lower_ascii(c.child);
                if (const auto* u = unit(c.object)) {
                    for (const auto& ch : u->children) {
                        if (ch.mesh && lower_ascii(ch.name) == key) {
                            world_.edit_anim_state(c.object).transforms[key] = {ch.id, c.offset, c.rotation};
                            return true;
                        }
                    }
                }
                checks.reject("unknown mesh child");
            } else if constexpr (std::is_same_v<T, cmd::SetChildEnabled>) {
                if (checks.check(c.object)) {
                    const model::UnitPrototype* u = unit(c.object);
                    const std::string key = lower_ascii(c.child);
                    const model::UnitChild* matched = nullptr;
                    if (u) {
                        for (const model::UnitChild& ch : u->children) {
                            if (lower_ascii(ch.name) == key) {
                                matched = &ch;
                                break;
                            }
                        }
                    }
                    if (matched) {
                        auto& anim = world_.edit_anim_state(c.object);
                        anim.children[key] = c.enabled;
                        const std::uint32_t slot = world_.slot(c.object);
                        if (slot != World::kNoSlot && !matched->commands.empty()) {
                            auto& cmds = world_.commands(slot);
                            if (c.enabled) {
                                for (const std::string& name : matched->commands) {
                                    const bool has = std::any_of(cmds.begin(), cmds.end(), [&](const ObjectCommand& oc) {
                                        return lower_ascii(oc.name) == lower_ascii(name);
                                    });
                                    if (!has) {
                                        cmds.push_back({name, true, true});
                                    }
                                }
                            } else {
                                auto kept_elsewhere = [&](const std::string& name) {
                                    const std::string lo = lower_ascii(name);
                                    for (const std::string& rc : u->commands) {
                                        if (lower_ascii(rc) == lo) {
                                            return true;
                                        }
                                    }
                                    for (const model::UnitChild& other : u->children) {
                                        if (&other == matched || other.name.empty() || !child_active(c.object, other.name)) {
                                            continue;
                                        }
                                        for (const std::string& oc : other.commands) {
                                            if (lower_ascii(oc) == lo) {
                                                return true;
                                            }
                                        }
                                    }
                                    return false;
                                };
                                for (const std::string& name : matched->commands) {
                                    if (kept_elsewhere(name)) {
                                        continue;
                                    }
                                    const std::string lo = lower_ascii(name);
                                    std::erase_if(cmds, [&](const ObjectCommand& oc) {
                                        return oc.from_child && lower_ascii(oc.name) == lo;
                                    });
                                }
                            }
                        }
                        if (!c.enabled) {
                            const std::string prefix = key + "/";
                            std::erase_if(anim.doors, [&](const auto& kv) {
                                return kv.first == key || kv.first.starts_with(prefix);
                            });
                            if (!matched->siren.empty() && siren_sound(c.object).empty()) {
                                const std::string siren_lo = lower_ascii(matched->siren);
                                std::erase_if(sounds_, [&](const ScriptSound& s) {
                                    return s.object == c.object && lower_ascii(s.path) == siren_lo;
                                });
                            }
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::PlayDoorAnimation>) {
                if (!checks.check(c.object)) return true;
                const model::UnitPrototype* u = unit(c.object);
                const std::string key = lower_ascii(c.door);
                bool known = key.empty();
                if (u && key.rfind("type:", 0) == 0) {
                    const int use = std::atoi(key.c_str() + 5);
                    known = std::any_of(u->doors.begin(), u->doors.end(), [&](const model::UnitDoor& d) {
                        return static_cast<int>(d.use) == use && child_active(c.object, d.attachment);
                    });
                } else if (u && !key.empty()) {
                    known = std::ranges::find(u->animations, key) != u->animations.end() ||
                            std::any_of(u->doors.begin(), u->doors.end(), [&](const model::UnitDoor& d) {
                                return lower_ascii(d.name) == key && child_active(c.object, d.attachment);
                            }) ||
                            std::any_of(u->children.begin(), u->children.end(), [&](const model::UnitChild& ch) {
                                return lower_ascii(ch.name) == key && child_active(c.object, ch.name);
                            });
                }
                if (known && std::isfinite(c.duration)) {
                    auto& doors = world_.edit_anim_state(c.object).doors;
                    const auto motion = std::make_pair(c.object, key);
                    float pose = c.open ? 0.0f : 1.0f;
                    if (const auto it = doors.find(key); it != doors.end()) {
                        const auto& old = it->second;
                        const float t = old.duration > 0
                            ? std::clamp(static_cast<float>(time() - old.started) / old.duration, 0.0f, 1.0f)
                            : 1.0f;
                        pose = std::lerp(old.start_pose, old.open ? 1.0f : 0.0f, t);
                        if (moving_doors_.contains(motion)) {
                            if (old.open == c.open) return true;
                            world_.events().raise({"AnimationInterrupted", c.object, old.person,
                                                   old.open ? 1 : 0, 0, pose, key, 0});
                        }
                    }
                    const float remaining = c.open ? 1.0f - pose : pose;
                    const float duration = std::max(0.0f, c.duration) * remaining;
                    doors[key] = DoorAnimation{c.open, duration, time(), c.person, pose};
                    moving_doors_[motion] = time() + duration;
                }
            } else if constexpr (std::is_same_v<T, cmd::PlaceInRightHand>) {
                if (checks.check(c.person) && world_.kind(world_.slot(c.person)) == ObjectKind::Person) {
                    Mover& m = world_.ensure_mover(c.person, default_params(ObjectKind::Person));
                    // A script may put its own case on the ground during treatment.
                    // Removing the hand prop must not bring back a second, native case.
                    if (c.model.empty() && m.hand_model && m.equipment == model::kEquipEmergencyCase &&
                        !m.actions.empty() && m.actions.front().type == Action::Type::Heal) {
                        auto& heal = m.actions.front();
                        heal.phase = static_cast<std::uint8_t>(TreatmentPhase::ScriptedCase);
                        heal.path = 0;
                        heal.timer = 0;
                    }
                    m.hand_model = animation_index(c.model);
                }
            }
            return true;
        },
        msg.command, false);
}

} // namespace oe::sim
