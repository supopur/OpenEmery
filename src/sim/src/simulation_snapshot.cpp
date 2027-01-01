#include "oe/sim/simulation.hpp"
#include "simulation_names.hpp"
#include "movement_rules.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string_view>
#include <utility>

namespace oe::sim {

using detail::lower_ascii;
using detail::occupied_getaway;

const ObjectState* Snapshot::find(ObjectId id) const {
    const auto it = std::lower_bound(objects.begin(), objects.end(), id,
                                     [](const ObjectState& s, ObjectId v) { return s.id < v; });
    return it != objects.end() && it->id == id ? &*it : nullptr;
}

void Simulation::count_pose_events() {
    for (const Event& e : events_) {
        if (const auto* shot = std::get_if<event::ShotFired>(&e)) {
            if (Mover* m = world_.mover(shot->shooter)) {
                ++m->pose_shots;
            }
            if (Mover* m = shot->hit ? world_.mover(shot->hit) : nullptr) {
                ++m->pose_hits;
            }
        } else if (const auto* fist = std::get_if<event::FistHit>(&e)) {
            if (Mover* m = world_.mover(fist->attacker)) {
                ++m->pose_blows;
            }
            if (Mover* m = world_.mover(fist->victim)) {
                ++m->pose_hits;
            }
        } else if (const auto* thrown = std::get_if<event::ThingThrown>(&e)) {
            if (Mover* m = world_.mover(thrown->thrower)) {
                ++m->pose_throws;
            }
        }
    }
}

// What a mover's pose needs (PoseState) from its front action, its aim and its counters.
namespace {
void set_bit(PoseState& pose, PoseBit bit) {
    pose.bits = static_cast<std::uint16_t>(pose.bits | bit);
}
} // namespace

bool Simulation::has_person_clip(std::string_view name) const {
    return setup_.person_actions.clip_seconds.contains(lower_ascii(std::string(name)));
}

std::uint32_t Simulation::action_clip(const Mover& m) {
    if (m.actions.empty() || !m.actions.front().started) return 0;
    const auto& a = m.actions.front();
    switch (a.type) {
    case Action::Type::SwitchAnim: return a.mode == 1 ? a.path : 0;
    case Action::Type::Heal:
    case Action::Type::OperatePump: return a.path;
    case Action::Type::WaterAir: return static_cast<WaterAirKind>(a.mode) == WaterAirKind::Dive ? a.path : 0;
    case Action::Type::Custom: return a.phase == kCustomWorking ? a.path : 0;
    case Action::Type::UseEquipment: return a.phase == 1 ? a.path : 0;
    case Action::Type::Order:
        switch (static_cast<OrderKind>(a.mode)) {
        case OrderKind::Halt:
        case OrderKind::Redirect:
        case OrderKind::SendPeople: return a.path;
        case OrderKind::PickUp: return a.phase >= 2 ? a.path : 0;
        case OrderKind::ScoutHouse:
        case OrderKind::Use:
        case OrderKind::Repair: return a.phase != 0 ? a.path : 0;
        default: return 0;
        }
    default: return 0;
    }
}

void Simulation::write_pose(const Mover& m, ObjectState& s) const {
    PoseState& pose = s.pose;
    pose = {};
    pose.shots = m.pose_shots;
    pose.blows = m.pose_blows;
    pose.hits = m.pose_hits;
    pose.throws = m.pose_throws;
    pose.anim_serial = m.anim_serial;
    if (m.running && m.speed > 0) {
        set_bit(pose, kPoseRunning);
    }
    if (!m.actions.empty()) {
        const Action& a = m.actions.front();
        pose.other = a.other;
        pose.mode = a.mode;
        pose.agent = a.agent;
        pose.phase = a.phase;
        if (a.type == Action::Type::Shoot) {
            set_bit(pose, kPoseAimAt);
        } else if (const auto clip = action_clip(m)) {
            s.animation = clip;
            set_bit(pose, kPoseActionClip);
        }
    }
    const CombatState& cs = world_.combat(m.id);
    if (!(pose.bits & kPoseAimAt) && cs.aim_target && cs.aim_until >= tick_) {
        // Between shots, or shooting while it does something else: still pointing the weapon.
        set_bit(pose, kPoseAimAt);
        pose.other = cs.aim_target;
    }
    const PersonState* ps = persons_.find(m.id);
    if (ps && ps->long_gun != LongGun::Rifle) {
        set_bit(pose, kPoseLightGun); // the MP5 and G36 aim standing
    } else if (cs.aiming) {
        set_bit(pose, kPoseKneel);
    }
}

void Simulation::write_person_pose(const PersonState& p, PoseState& pose) const {
    // A dog walks beside its handler. Neither actor uses the prisoner escort pose.
    if (p.led_by && !p.rescue_dog) {
        set_bit(pose, kPoseLed);
        pose.other = p.led_by; // it does nothing else while held
    }
    if (p.carried_by && stretcher_teams_.contains(p.carried_by)) {
        set_bit(pose, kPoseStretcher);
    }
    if (const auto* held = p.leading ? persons_.find(p.leading) : nullptr; held && !held->rescue_dog) {
        set_bit(pose, kPoseLeading);
        if (!pose.other) {
            pose.other = p.leading;
        }
    }
    if (p.role == PersonRole::Civilian) {
        if (p.behaviour == 2) { // BEHAVIOUR_CIVILIAN_HOSTAGE
            set_bit(pose, kPoseHostage);
        }
        if (p.behaviour == 6 || p.fleeing) { // BEHAVIOUR_CIVILIAN_PANIC
            set_bit(pose, kPosePanic);
        }
    } else if (p.role == PersonRole::Gangster) {
        set_bit(pose, kPoseGangster);
    } else if (p.role == PersonRole::Squad && p.squad_type == 2) {
        set_bit(pose, kPosePolice);
    }
}

void Simulation::write_lights(Snapshot& out) const {
    auto& lights = out.lights.refill();
    out.searchlights.clear();
    for (const auto& [id, l] : world_.light_states()) {
        if (l.searchlight && world_.exists(id)) {
            out.searchlights.push_back({id, follow_target(id)});
        }
    }
    std::sort(out.searchlights.begin(), out.searchlights.end(),
              [](const SearchlightState& a, const SearchlightState& b) { return a.id < b.id; });
    std::size_t n = 0;
    for (const auto& [id, l] : world_.light_states()) {
        if (!world_.exists(id)) continue;
        const auto kind = world_.kind(world_.slot(id));
        const bool fixed = kind != ObjectKind::Vehicle && kind != ObjectKind::Person;
        // No snapshot record means automatic night lighting on static scenery.
        // Preserve an explicit off even with no other switches, and don't let
        // disabling just one lamp turn off the rest of an automatic group.
        std::uint16_t groups = l.groups();
        if (fixed && !l.head_controlled && night()) groups |= light_bit(model::LightGroup::Head);
        if (kind == ObjectKind::Vehicle && l.head_controlled && day_cycle_ && !vehicle_headlight_time())
            groups = static_cast<std::uint16_t>(groups & ~light_bit(model::LightGroup::Head));
        if (groups == 0 && l.disabled.empty() && !l.extended() && !(fixed && l.head_controlled)) {
            continue;
        }
        if (n == lights.size()) {
            lights.emplace_back();
        }
        ObjectLights& o = lights[n++];
        o.id = id;
        o.groups = groups;
        for (std::uint32_t g = 0; g < model::kLightGroupCount; ++g) {
            o.since[g] = static_cast<double>(l.since[g]) * dt_;
        }
        o.disabled.assign(l.disabled.begin(), l.disabled.end());
        o.on_groups.assign(l.groups_on.begin(), l.groups_on.end());
        o.beacons.assign(l.beacons.begin(), l.beacons.end());
        o.sync = l.sync;
    }
    lights.resize(n);
    std::sort(lights.begin(), lights.end(),
              [](const ObjectLights& a, const ObjectLights& b) { return a.id < b.id; });
}

void Simulation::write_snapshot(Snapshot& out) const {
    out.tick = tick_;
    out.time = time();
    out.time_of_day = time_of_day_;
    out.night = night();
    out.event_frequency_factor = freeplay_.event_frequency_factor;
    out.freeplay = setup_.freeplay;
    out.freeplay_score = freeplay_.score;
    out.freeplay_events = freeplay_.active_events;
    out.freeplay_tasks = freeplay_.tasks_view;
    out.freeplay_over = freeplay_.over;
    out.inactive_liquids.assign(inactive_liquids_.begin(), inactive_liquids_.end());
    std::sort(out.inactive_liquids.begin(), out.inactive_liquids.end());
    out.script_audio = script_audio_;
    out.weather = freeplay_.weather;
    if (time() < freeplay_.hail_until) {
        out.weather.hail = true;
        out.weather.rain = 0.25f;
    }
    out.weather_now = weather_.now();
    out.weather_target = weather_.target();
    out.weather_grids = weather_.view();
    write_vehicle_snow(out);
    out.look_overrides = look_overrides_;
    write_effects(out);
    out.mission_objectives = mission_.objectives;
    out.mission_countdown = mission_.countdown;
    out.mission = mission_.status;
    const auto& movers = world_.movers();
    out.objects.resize(movers.size());
    for (std::size_t i = 0; i < movers.size(); ++i) {
        const Mover& m = movers[i];
        ObjectState& s = out.objects[i];
        s.id = m.id;
        s.flags = world_.flags(m.slot) | (m.actions.empty() ? 0u : static_cast<std::uint32_t>(kBusy)) |
                  (is_player_unit(m.id) ? static_cast<std::uint32_t>(kPlayerUnit) : 0u);
        // Under a roof: map residents and people who walked in. A script's "virtual house" people stand out in the
        // world, and a casualty stays in sight to be found.
        const auto house_slot = m.house && m.house_entry != HouseEntry::Assigned
                                    ? world_.slot(m.house) : World::kNoSlot;
        const PersonState* indoors = house_slot != World::kNoSlot ? persons_.find(m.id) : nullptr;
        if ((s.flags & kUnplaced) || (house_slot != World::kNoSlot &&
            world_.kind(house_slot) == ObjectKind::OpenHouse && !(world_.flags(house_slot) & kRoofOff) &&
            !(indoors && (indoors->injured || indoors->dead)))) {
            s.flags |= kHidden;
        }
        if (world_.kind(m.slot) == ObjectKind::Vehicle && (s.flags & kCommandabilitySet) &&
            !(s.flags & (kCommandable | kPublicSelection))) {
            s.flags |= kNotSelectable; // as Simulation::selectable_by
        }
        s.position = world_.position(m.slot);
        if (m.vehicle && !(s.flags & kUnplaced)) {
            const auto* carrier = world_.mover(m.vehicle);
            if (carrier && !carrier->actions.empty() && !(world_.flags(carrier->slot) & (kHidden | kUnplaced))) {
                const auto& job = carrier->actions.front();
                if (job.type == Action::Type::WaterAir && job.subject == m.id && job.timer > 0 &&
                    static_cast<WaterAirKind>(job.mode) == WaterAirKind::LetDownEngineer) {
                    const auto from = world_.position(carrier->slot);
                    const float t = std::clamp(1 - job.value / job.timer, 0.f, 1.f);
                    s.position = {std::lerp(from.x, job.target.x, t), std::lerp(from.y, job.target.y, t),
                                  std::lerp(from.z, job.target.z, t)};
                    s.flags = (s.flags & ~(kHidden | kInVehicle | kCommandable)) | kNotSelectable | kBusy;
                }
            }
        }
        s.heading = m.heading;
        s.speed = m.speed;
        s.rotation = world_.rotation(m.slot);
        s.equipment = equipment(m.id);
        s.vehicle_type = (s.flags & kPlayerUnit) && world_.kind(m.slot) == ObjectKind::Vehicle
                             ? vehicle_type(m.id)
                             : 0;
        if (occupied_getaway(*this, m) || (!m.actions.empty() && m.actions.front().type == Action::Type::Evade))
            s.flags |= kFleeingSuspect;
        s.animation = m.animation;
        s.hand_model = m.hand_model;
        s.action = m.actions.empty() ? 0 : static_cast<std::uint8_t>(static_cast<int>(m.actions.front().type) + 1);
        s.sustained = m.sustained ? static_cast<std::uint8_t>(static_cast<int>(m.sustained->type) + 1) : 0;
        write_pose(m, s);
        s.health = 1;
        if (world_.kind(m.slot) == ObjectKind::Vehicle && !m.gave_up && !m.actions.empty() &&
            m.actions.front().type == Action::Type::Evade)
            s.flags |= kFleeingSuspect;
        if (world_.kind(m.slot) == ObjectKind::Vehicle && fire_.is_smoking(m.id) && !fire_.is_burning(m.id))
            s.flags |= kSmoking;
        if (const PersonState* p = persons_.find(m.id)) {
            const float limit = p->injured ? p->max_life : p->max_health;
            const float value = p->injured ? p->life : p->health;
            s.health = limit > 0 ? std::clamp(value / limit, 0.f, 1.f) : 0.f;
            s.flags |= p->dead ? kDead : p->injured ? kInjured : 0u;
            if (p->injured && p->animal_casualty()) s.flags |= kAnimalCasualty;
            if (p->role == PersonRole::Gangster && p->fleeing && !p->arrested && !p->dead && !p->injured)
                s.flags |= kFleeingSuspect;
            if (p->dying > 0) {
                s.flags |= kDying;
                s.health = std::clamp(p->dying / persons_.rules().revival_reserve, 0.0f, 1.0f);
            }
            s.flags |= p->carried_by ? kCarried : 0u;
            s.patient = p->carrying;
            write_person_pose(*p, s.pose);
            if (!m.vehicle && !p->carried_by && !(s.flags & kHidden) && inside_water(m.id)) {
                set_bit(s.pose, kPoseSwimming);
                if (world_.find_command(m.slot, "Dive")) set_bit(s.pose, kPoseDiver);
                if (p->drowning()) set_bit(s.pose, kPoseDrowning);
            }
        } else if (const float max_energy = fire_.max_energy(m.id); max_energy > 0) {
            s.health = std::clamp(fire_.energy(m.id) / max_energy, 0.0f, 1.0f);
        }
    }
    // Objects a script created and never moved (BFERF's triage tags): where they are, to be drawn.
    bool added = false;
    for (const ObjectId id : created_) {
        const std::uint32_t slot = world_.slot(id);
        if (slot == World::kNoSlot || world_.mover(id)) {
            continue;
        }
        ObjectState& s = out.objects.emplace_back();
        s.id = id;
        s.flags = world_.flags(slot);
        if (s.flags & kUnplaced) s.flags |= kHidden;
        s.position = world_.position(slot);
        s.rotation = world_.rotation(slot);
        s.health = 1;
        added = true;
    }
    if (added) {
        std::sort(out.objects.begin(), out.objects.end(),
                  [](const ObjectState& a, const ObjectState& b) { return a.id < b.id; });
    }
    // Who treats whom this tick.
    for (const PersonState& p : persons_.all()) {
        if (p.healer && persons_.being_treated(p, tick_)) {
            const auto it = std::lower_bound(out.objects.begin(), out.objects.end(), p.healer,
                                             [](const ObjectState& o, ObjectId id) { return o.id < id; });
            if (it != out.objects.end() && it->id == p.healer) {
                it->patient = p.id;
            }
        }
    }
    write_struggles(out); // arrests and fist fights, for drawing
    if (!animation_names_ || animation_names_->size() != animations_.size()) {
        animation_names_ = std::make_shared<const std::vector<std::string>>(animations_);
    }
    out.animation_names = animation_names_;
    write_lights(out);
    out.game_speed = game_speed_;
    out.money = money_;
    write_fleet(out);
    out.camera_min_z = camera_min_z_;
    out.camera_max_z = camera_max_z_;
    out.traffic_enabled = setup_.traffic;
    out.kind_counts.fill(0);
    for (std::size_t s = 0; s < world_.size(); ++s) {
        const auto k = static_cast<std::size_t>(world_.kind(static_cast<std::uint32_t>(s)));
        if (k < out.kind_counts.size()) {
            ++out.kind_counts[k];
        }
    }
    out.events.clear(); // DamageDone is for scripts only
    std::ranges::copy_if(events_, std::back_inserter(out.events),
                         [](const Event& e) { return !std::holds_alternative<event::DamageDone>(e); });
    auto& spawned = out.spawned.refill();
    spawned.clear();
    const auto reshaped = [&](ObjectId id) { return std::ranges::find(reshaped_, id) != reshaped_.end(); };
    for (const auto& t : traffic_) {
        if (t.spawner >= spawners_.size() || reshaped(t.id)) continue; // already placed on the map; below
        spawned.push_back({t.id, t.prototype, {}, world_.mover(t.id) && world_.mover(t.id)->vehicle_like()});
    }
    for (const ObjectId id : created_) {
        const std::uint32_t s = world_.slot(id);
        if (s != World::kNoSlot) {
            spawned.push_back({id, world_.prototype(s), world_.name(s), world_.kind(s) == ObjectKind::Vehicle});
        }
    }
    for (const ObjectId id : reshaped_) { // BFERF's oil under absorbent: clients draw the new prototype
        const std::uint32_t s = world_.slot(id);
        if (s != World::kNoSlot && world_.mover(id) && !created_by_command(id)) {
            spawned.push_back({id, world_.prototype(s), world_.name(s), world_.kind(s) == ObjectKind::Vehicle});
        }
    }
    std::sort(spawned.begin(), spawned.end(),
              [](const Snapshot::Spawned& a, const Snapshot::Spawned& b) { return a.id < b.id; });
    fire_.write_emitters(out.fire_emitters);
    // Nothing is to be seen of what a callout has not revealed yet.
    std::erase_if(out.fire_emitters, [&](const FireEmitter& e) { return callouts_.hides(e.object); });
    fire_.write_burn_amounts(out.burn_amounts);
    fire_.write_ignition_progress(out.ignition_progress);
    out.wind_direction = fire_.wind_direction();
    out.sounds.assign(sounds_.begin(), sounds_.end());
    // An unplaced helper owns the lifetime only. Clients interpolate the sample's
    // own positions instead of looking up the helper at the origin.
    for (auto& sound : out.sounds) {
        const auto slot = world_.slot(sound.object);
        if (slot != World::kNoSlot && (world_.flags(slot) & kUnplaced)) sound.object = {};
    }
    out.wind_speed = fire_.wind_speed();
    out.data = world_.data().view();
    out.tags = world_.tag_view();
    out.timers = world_.timers().view(dt_);
    out.script_events = world_.events().view();
    out.config = world_.config().view();
    out.callouts = callouts_.view();
    write_hoses(out.hoses);
    out.water_tanks.clear();
    for (const auto& [id, tank] : water_tanks_) out.water_tanks.push_back(tank);
    std::ranges::sort(out.water_tanks, {}, &WaterTank::vehicle);
    out.agent_jets.assign(jets_.begin(), jets_.end());
    out.recent_fire_events.assign(recent_fire_events_.begin(), recent_fire_events_.end());
    out.recent_combat_events.assign(recent_combat_events_.begin(), recent_combat_events_.end());
    out.blood.clear();
    for (const PersonState& p : persons_.all()) {
        if (p.bleeding > 0 || p.blood_puddle) {
            out.blood.push_back({p.id, p.bleeding, p.blood_puddle});
        }
    }
    std::sort(out.blood.begin(), out.blood.end(),
              [](const BloodState& a, const BloodState& b) { return a.id < b.id; });
    write_contamination(out);
    out.vehicle_dents = dents_;
    write_scenes(out);
    // Children scripts switched (in id order: anims_ is a map).
    auto& children = out.child_states.refill();
    children.clear();
    for (const auto& [id, anim] : world_.anim_states()) {
        const model::UnitPrototype* u = anim.children.empty() && anim.doors.empty() ? nullptr : unit(id);
        const auto* rig = aerial(id);
        const bool mesh = anim.started >= 0 && world_.kind(world_.slot(id)) != ObjectKind::Person;
        const auto ladder = ladder_pose(id);
        const CraneState* boom = crane(id);
        if (!u && anim.doors.empty() && anim.transforms.empty() && !rig && !mesh && !ladder && !boom) continue;
        ChildStates states{id, {}, {}, {}};
        if (mesh) {
            states.animation = anim.animation;
            states.started = anim.started;
            states.offset = anim.time;
            states.playing = anim.playing;
        }
        if (rig && rig->active()) {
            states.lift = rig->lift;
            states.joints = rig->joints();
        }
        if (ladder) states.joints = ladder->joints();
        if (boom) states.joints = boom->pose.joints();
        // A vehicle's doors go out one by one as "door:<child id>", whatever a script named them by.
        const bool vehicle = world_.kind(world_.slot(id)) == ObjectKind::Vehicle;
        for (const bool swings : {false, true})
        for (const auto& [key, d] : anim.doors) {
            if (key.starts_with("swing:") != swings) continue;
            const DoorMotion motion{key, d.start_pose, d.open, d.started, d.duration, d.hold};
            if (key.starts_with("swing:")) {
                const std::string door = "door:" + key.substr(6);
                // Not over one that a script holds open; a script's shut door gives way.
                const auto other = std::find_if(states.doors.begin(), states.doors.end(),
                                                [&](const DoorMotion& o) { return o.attachment == door; });
                DoorMotion swung = motion;
                swung.attachment = door;
                if (other == states.doors.end()) {
                    states.doors.push_back(swung);
                } else if (!other->open) {
                    *other = swung;
                }
                continue;
            }
            states.doors.push_back(motion);
            if (!vehicle || !u || key.empty()) continue;
            for (const model::UnitDoor& leaf : u->doors) {
                if (key == "type:" + std::to_string(static_cast<int>(leaf.use)) || key == lower_ascii(leaf.name)) {
                    states.doors.push_back(motion);
                    states.doors.back().attachment = "door:" + std::to_string(leaf.id);
                    // Hinged doors swing briskly, whatever time the script gave; cargo ramps do not.
                    if (leaf.use != model::DoorUse::Special) {
                        states.doors.back().duration = std::min(d.duration, 0.35f);
                    }
                }
            }
        }
        if (u) for (const model::UnitChild& c : u->children) {
            const auto it = anim.children.find(lower_ascii(c.name));
            if (it != anim.children.end()) {
                (it->second ? states.on : states.off).push_back(c.id);
            }
        }
        for (const auto& [name, transform] : anim.transforms)
            states.transforms.push_back(transform);
        std::ranges::sort(states.transforms, {}, &ChildTransform::id);
        if (mesh || !states.transforms.empty() || !states.on.empty() || !states.off.empty() ||
            !states.doors.empty() || !states.joints.empty()) {
            children.push_back(std::move(states));
        }
    }
    write_player(kHostPlayer, watched_, out);
    out.fire_stats = fire_.stats();
    if (fire_params_requested_) {
        out.fire_params = fire_.params();
        fire_params_requested_ = false;
    } else {
        out.fire_params.reset();
    }
}

void Simulation::write_player(PlayerId player, ObjectId watched, Snapshot& out) const {
    const PlayerView& view = view_of(player);
    out.camera_jump = view.jumps;
    out.camera_jump_eye = view.jump_eye;
    out.script_camera = view.camera;
    const auto groups = groups_.find(player.value);
    for (std::size_t g = 0; g < out.groups.size(); ++g) {
        if (groups == groups_.end()) {
            out.groups[g].clear();
        } else {
            out.groups[g].assign(groups->second[g].begin(), groups->second[g].end());
        }
    }
    out.selected.clear();
    world_.for_each_selected(player, [&](ObjectId id) { out.selected.push_back(id); });
    std::sort(out.selected.begin(), out.selected.end());
    // A message about an object is for its owner (everybody, if it has none).
    out.messages.clear();
    for (const TextMessage& m : messages_) {
        const std::uint32_t s = m.object ? world_.slot(m.object) : World::kNoSlot;
        if (s == World::kNoSlot || world_.owner(s) == kNoPlayer || world_.owner(s) == player) {
            out.messages.push_back(m);
        }
    }
    out.script_ui = world_.script_ui().view(player);
    out.interface_parts = world_.script_ui().parts(player);
    out.watched = watched;
    out.watched_route.clear();
    if (const Mover* m = world_.mover(watched)) {
        if (m->next < m->route.size()) {
            out.watched_route.push_back(world_.position(m->slot));
            for (std::size_t i = m->next; i < m->route.size(); ++i) {
                out.watched_route.push_back(m->route[i].position);
            }
        }
    }
    fire_.write_object_fires(watched, out.watched_fires);
    out.watched_heat_dose = watched ? fire_.heat_dose(watched) : 0.0f;
    out.watched_smoke_fed = watched ? fire_.smoke_fed(watched) : 0.0f;
}

void interpolate(const ObjectState& a, const ObjectState& b, float t, Vec3& position, Mat3& rotation) {
    position = lerp(a.position, b.position, t);
    if ((a.flags & kUpright) && (b.flags & kUpright)) {
        rotation = rotation_z(a.heading + wrap_angle(b.heading - a.heading) * t);
        return;
    }
    // Tilted (a vehicle on a slope): blend the forward and up axes and square them again. A
    // big jump (placed, turned by a script) is not blended.
    const Vec3 xa{a.rotation.m[0][0], a.rotation.m[1][0], a.rotation.m[2][0]};
    const Vec3 xb{b.rotation.m[0][0], b.rotation.m[1][0], b.rotation.m[2][0]};
    const Vec3 za{a.rotation.m[0][2], a.rotation.m[1][2], a.rotation.m[2][2]};
    const Vec3 zb{b.rotation.m[0][2], b.rotation.m[1][2], b.rotation.m[2][2]};
    auto dot = [](Vec3 u, Vec3 v) { return u.x * v.x + u.y * v.y + u.z * v.z; };
    if (dot(xa, xb) < 0.8f || dot(za, zb) < 0.8f) {
        rotation = t < 0.5f ? a.rotation : b.rotation;
        return;
    }
    auto normalize = [&](Vec3 v) { return v * (1 / std::sqrt(std::max(dot(v, v), 1e-12f))); };
    const Vec3 x = normalize(lerp(xa, xb, t));
    Vec3 z = lerp(za, zb, t);
    z = normalize(z - x * dot(z, x));
    const Vec3 y{z.y * x.z - z.z * x.y, z.z * x.x - z.x * x.z, z.x * x.y - z.y * x.x};
    for (int i = 0; i < 3; ++i) {
        const float xi = i == 0 ? x.x : i == 1 ? x.y : x.z;
        const float yi = i == 0 ? y.x : i == 1 ? y.y : y.z;
        const float zi = i == 0 ? z.x : i == 1 ? z.y : z.z;
        rotation.m[i] = {xi, yi, zi};
    }
}

} // namespace oe::sim
