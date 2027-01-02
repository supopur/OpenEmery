// Behaviour and fleeing of persons (docs/sim.md, "Behaviour and fleeing").
#include "oe/sim/simulation.hpp"

#include "oe/sim/queries.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>

namespace oe::sim {

namespace {

constexpr float kDangerSearch = 3000;     // how far a fleeing person looks for what it flees from
constexpr std::uint64_t kRetryTicks = 20; // between two flights
constexpr std::uint8_t kMaxTries = 3;     // flights that did not get far enough before calming down anyway
constexpr float kHuntedReach = 3000;      // a hunted person keeps running while a player's unit is this near
constexpr float kHuntedNotice = 1500;     // and starts again when one comes this near

bool free_to_run(const Mover& m) {
    return !m.vehicle && !m.house && !m.vehicle_like();
}

} // namespace

std::optional<std::uint32_t> Simulation::find_path_index(const std::string& name, std::uint32_t id) const {
    // A path still being made (one point) cannot be followed yet.
    const auto usable = [&](const MapPath& p) { return !p.removed && (!p.made || p.points.size() >= 2); };
    if (id != 0) {
        return id <= paths_.size() && usable(paths_[id - 1]) ? std::optional{id - 1} : std::nullopt;
    }
    if (name.empty()) {
        return std::nullopt;
    }
    for (std::uint32_t i = 0; i < paths_.size(); ++i) {
        if (usable(paths_[i]) && same_command_name(paths_[i].name, name)) {
            return i;
        }
    }
    return std::nullopt;
}

void Simulation::apply_behaviour(const cmd::SetPersonBehaviour& c) {
    PersonState* p = persons_.find(c.person);
    Mover* m = world_.mover(c.person);
    if (!p) {
        return;
    }
    switch (c.what) {
    case cmd::BehaviourSetting::Behaviour:
        p->behaviour = static_cast<std::int32_t>(c.value);
        {
            GangsterMemory& mem = npc_.memory[c.person.value];
            mem.behaviour_set = true;
            mem.riot = -1;
            mem.has_post = false; // a guard guards where it is now
        }
        break;
    case cmd::BehaviourSetting::Fleeing:
        if (!c.flag) {
            p->fleeing = false;
            p->flee_on_path = false;
            if (m) { // drop the flights it has queued
                const bool front = !m->actions.empty() && m->actions.front().type == Action::Type::Flee;
                std::erase_if(m->actions, [](const Action& a) { return a.type == Action::Type::Flee; });
                if (front) {
                    m->route.clear();
                    m->next = 0;
                    m->speed = 0;
                    if (!m->actions.empty()) {
                        m->actions.front().started = false;
                    }
                }
            }
        } else if (m && (free_to_run(*m) || (m->vehicle && !m->vehicle_like() && !m->house)) && !p->injured &&
                   !p->dead) {
            // Scripts (e.g. FOXChase) often queue PushActionLeaveCar and immediately call
            // SetFleeing(true) while the person is still inside the vehicle; keep the flag so
            // update_behaviour starts the flight as soon as LeaveVehicle finishes.
            const Mover* host = m->vehicle ? world_.mover(m->vehicle) : nullptr;
            const Vec3 pos = host ? world_.position(host->slot) : world_.position(m->slot);
            p->fleeing = true;
            p->flee_panic = c.value != 0;
            p->flee_from = flee_danger(*p, pos, host ? host->heading : m->heading);
            p->flee_range = setup_.behaviour.flee_range;
            // A distant squad member must not make a newly ordered flight end before its first step.
            if (distance_xy(pos, p->flee_from) >= p->flee_range)
                p->flee_from = pos - Vec3{std::cos(m->heading), std::sin(m->heading), 0};
            p->flee_tries = 0;
            p->flee_retry = 0;
            p->resorting = false;
        }
        break;
    case cmd::BehaviourSetting::NeverResort:
        p->never_resort = c.flag;
        break;
    case cmd::BehaviourSetting::EscapePath:
        p->escape_path = c.text;
        break;
    case cmd::BehaviourSetting::StandardPath:
        p->standard_path = c.text;
        break;
    case cmd::BehaviourSetting::CivilsFleeing:
        p->civils_fleeing = c.flag;
        npc_.memory[c.person.value].civils_fleeing = c.flag ? 1 : 0; // a script decided: no automatic panic
        break;
    case cmd::BehaviourSetting::CivilsFleeRange:
        if (c.value >= 0) {
            p->civils_flee_range = c.value;
        }
        break;
    case cmd::BehaviourSetting::EnteredHouse:
        if (m && !m->vehicle) {
            const auto hs = c.house ? world_.slot(c.house) : World::kNoSlot;
            if (m->house != c.house) {
                m->house_entry = HouseEntry::Assigned; // only assigned: they stay in sight
            }
            if (hs != World::kNoSlot) {
                m->house = c.house;
                for (auto& pad : jumppads_) {
                    if (pad.house == m->house) pad.check_occupants = true;
                }
                world_.set_flags(m->slot, world_.flags(m->slot) | kInHouse);
            } else if (m->house) {
                m->house = kNoObject;
                world_.set_flags(m->slot, world_.flags(m->slot) & ~kInHouse);
            }
        }
        break;
    case cmd::BehaviourSetting::ActiveShooter:
        set_active_shooter(*p, m, c.flag, c.value);
        break;
    case cmd::BehaviourSetting::ShooterSurrender:
        if (ActiveShooter* s = npc_.shooter(c.person)) {
            s->surrender = c.flag;
        }
        break;
    case cmd::BehaviourSetting::ShooterSightAngle:
        if (ActiveShooter* s = npc_.shooter(c.person); s && std::isfinite(c.value)) {
            s->sight_angle = std::clamp(c.value, 0.0f, 360.0f);
        }
        break;
    }
}

// Civilians within `range` of `at` run from it (a gangster attacking, a shot). Hostages stay,
// and so do those who cannot run (in a vehicle or a house, carried, led, down).
void Simulation::scare_civilians(Vec3 at, float range, ObjectId source) {
    if (range <= 0) {
        return;
    }
    static thread_local std::vector<QueryHit> found;
    QueryFilter filter;
    filter.kinds = kQueryPersons;
    filter.exclude = source;
    query_radius(world_, at, range, filter, found);
    for (const QueryHit& hit : found) {
        PersonState* q = persons_.find(hit.id);
        if (!q || q->role != PersonRole::Civilian || q->fleeing || q->injured || q->dead || q->carried_by ||
            q->led_by || q->arrested || q->behaviour == kBehaviourCivilianHostage) {
            continue;
        }
        const Mover* qm = world_.mover(hit.id);
        if (!qm || !free_to_run(*qm)) {
            continue;
        }
        q->fleeing = true;
        q->flee_from = at;
        q->flee_range = range + setup_.behaviour.safe_margin;
        q->flee_tries = 0;
        q->flee_retry = 0;
        q->resorting = false;
    }
}

// What a person runs from when a script just says "flee": the nearest person that makes
// civilians flee or is a gangster, else the nearest squad member, else a spot behind
// (**likely**: the original's choice is not known).
Vec3 Simulation::flee_danger(const PersonState& p, Vec3 pos, float heading) const {
    static thread_local std::vector<QueryHit> nearby;
    QueryFilter filter;
    filter.kinds = kQueryPersons | kQueryHidden;
    filter.exclude = p.id;
    query_radius(world_, pos, kDangerSearch, filter, nearby);
    // Sorted by distance then id. A gangster runs from the nearest squad member.
    // Everybody else remembers the nearest squad member only as a fallback.
    ObjectId squad;
    for (const QueryHit& hit : nearby) {
        const PersonState* other = persons_.find(hit.id);
        if (!other || other->dead || other->injured || hit.distance_sq >= kDangerSearch * kDangerSearch) {
            continue;
        }
        const bool danger = p.role == PersonRole::Gangster
                                ? other->role == PersonRole::Squad
                                : other->civils_fleeing || other->role == PersonRole::Gangster;
        if (danger) {
            return world_.position(world_.slot(hit.id));
        }
        if (!squad && other->role == PersonRole::Squad) {
            squad = hit.id;
        }
    }
    if (squad) {
        return world_.position(world_.slot(squad));
    }
    return pos - Vec3{std::cos(heading), std::sin(heading), 0} * 100.0f;
}

// A place for `m` to run to: at least `range` from `danger`, reachable, preferably out of
// the danger's line (the grid says the line is blocked), and not far from where the person is.
std::optional<Vec3> Simulation::safe_spot(const Mover& m, Vec3 pos, Vec3 danger, float range) const {
    Vec3 away = pos - danger;
    away.z = 0;
    const float len = length_xy(away);
    away = len > 1 ? away * (1 / len) : Vec3{1, 0, 0};
    const float base = std::atan2(away.y, away.x);
    const float margin = setup_.behaviour.safe_margin;
    if (grid_.empty()) {
        return danger + away * (range + margin);
    }
    const MoverClass cls = m.params.mover_class;
    // An unarmed gangster on the run looks for people to vanish among (**likely**: the editor
    // manual's "flees and hides among civilians" for BEHAVIOUR_GANGSTER_CIVILUNARMED).
    const PersonState* self = persons_.find(m.id);
    const bool hide = self && self->role == PersonRole::Gangster &&
                      self->behaviour == static_cast<std::int32_t>(GangsterBehaviour::CivilUnarmed);
    QueryFilter civilians;
    civilians.kinds = kQueryPersons;
    civilians.owner = 0;
    civilians.exclude = m.id;
    std::optional<Vec3> best;
    float best_score = std::numeric_limits<float>::max();
    for (int k = 0; k < 12; ++k) { // straight away first, then 30 degrees to either side, ...
        const float dev =
            static_cast<float>((k + 1) / 2) * (std::numbers::pi_v<float> / 6) * (k % 2 == 1 ? 1.0f : -1.0f);
        const Vec3 dir{std::cos(base + dev), std::sin(base + dev), 0};
        for (const float extra : {margin, margin + 300.0f}) {
            const auto spot = grid_.nearest_passable(cls, danger + dir * (range + extra), 300);
            if (!spot || distance_xy(*spot, danger) < range) {
                continue;
            }
            const bool seen = grid_.line_passable(cls, danger, *spot);
            float score = distance_xy(pos, *spot) + (seen ? 500.0f : 0.0f);
            if (hide) {
                const std::size_t around = std::min<std::size_t>(4, query_count(world_, *spot, 600, civilians));
                score -= 200.0f * static_cast<float>(around);
            }
            if (score < best_score) {
                best_score = score;
                best = *spot;
            }
        }
    }
    if (best) {
        return best;
    }
    return grid_.nearest_passable(cls, danger + away * (range + margin), 2000);
}

void Simulation::start_flight(PersonState& p, Mover& m) {
    Action a;
    a.type = Action::Type::Flee;
    a.target = p.flee_from;
    a.value = p.flee_range;
    p.flee_on_path = false;
    if (setup_.behaviour.legacy_escape_paths) {
        if (const auto idx = find_path_index(p.escape_path); idx && paths_[*idx].points.size() >= 2) {
            a.mode = 1;
            a.path = *idx;
            p.flee_on_path = true;
        }
    }
    push_action(m.id, a, m.actions.empty() ? ActionInsert::Append : ActionInsert::Insert);
    p.flee_retry = tick_ + kRetryTicks;
    ++p.flee_tries;
}

// The danger has passed: the person stops running and, unless it never does, walks back
// to its standard path (when it has nothing else to do).
void Simulation::calm_down(PersonState& p, Mover& m) {
    p.fleeing = false;
    p.flee_on_path = false;
    p.flee_tries = 0;
    if (p.never_resort || m.vehicle || m.house || !m.actions.empty()) {
        return;
    }
    if (const auto idx = find_path_index(p.standard_path); idx && paths_[*idx].points.size() >= 2) {
        Action a;
        a.type = Action::Type::FollowPath;
        a.path = *idx;
        push_action(m.id, a, ActionInsert::Append);
        p.resorting = true;
    }
}

bool Simulation::runs_now(const Mover& m) const {
    const BehaviourRules& r = setup_.behaviour;
    if ((!r.alert_running && !r.squad_always_run) || m.sustained) { // shooting or spraying while it walks: no running
        return false;
    }
    const PersonState* p = persons_.find(m.id);
    if (!p || p->dead || p->injured || p->carried_by || p->carrying || p->leading || p->led_by ||
        p->arrested) {
        return false;
    }
    if (p->fleeing && p->role != PersonRole::Squad) {
        return true;
    }
    if (p->role == PersonRole::Squad) {
        if (r.squad_always_run) return true;
        // Look through the approach, including a turn, door animation or wait.
        // Mods also finish boarding and locker visits with a command on the vehicle.
        for (const Action& a : m.actions) {
            switch (a.type) {
            case Action::Type::Move:
            case Action::Type::TurnTo:
            case Action::Type::Wait:
            case Action::Type::SwitchAnim: continue;
            case Action::Type::EnterVehicle:
            case Action::Type::GetEquipment:
            case Action::Type::Heal:
            case Action::Type::Extinguish:
            case Action::Type::Cool:
            case Action::Type::UseEquipment: return true;
            case Action::Type::ExecuteCommand:
                if (a.other && world_.exists(a.other) && world_.kind(world_.slot(a.other)) == ObjectKind::Vehicle)
                    return true;
                break;
            default: break;
            }
            break;
        }
    }
    return r.alert_running &&
           (p->alert_until > tick_ || (p->max_health > 0 && p->health < p->max_health * r.low_health));
}

void Simulation::update_alerts() {
    const BehaviourRules& r = setup_.behaviour;
    if (!r.alert_running && r.police_respond_range <= 0) {
        return;
    }
    const auto until = [&](float seconds) { return tick_ + static_cast<std::uint64_t>(std::ceil(seconds / dt_)); };
    const auto alert = [&](ObjectId id, std::uint64_t t) {
        if (PersonState* q = id ? persons_.find(id) : nullptr) {
            q->alert_until = std::max(q->alert_until, t);
        }
    };
    static thread_local std::vector<QueryHit> found;
    QueryFilter persons_only;
    persons_only.kinds = kQueryPersons;
    const auto alert_around = [&](Vec3 at, float range, std::uint64_t t) {
        query_radius(world_, at, range, persons_only, found);
        for (const QueryHit& hit : found) {
            alert(hit.id, t);
        }
    };
    for (const Event& e : events_) {
        if (const auto* shot = std::get_if<event::ShotFired>(&e)) {
            const std::uint64_t fought = until(r.fight_memory);
            alert(shot->shooter, fought);
            alert(shot->target, fought);
            alert(shot->hit, fought);
            if (r.alert_running && r.shot_alert_range > 0) {
                alert_around(shot->origin, r.shot_alert_range, until(r.shot_alert_time));
                alert_around(shot->impact, r.shot_alert_range * 0.5f, until(r.shot_alert_time));
            }
            // A shot by someone who is not squad (a gangster, a getaway car): police answer it.
            const PersonState* sp = persons_.find(shot->shooter);
            if (!(sp && sp->role == PersonRole::Squad) && hostile_fire_.size() < 64) {
                hostile_fire_.emplace_back(shot->shooter, shot->origin);
            }
        } else if (const auto* fist = std::get_if<event::FistHit>(&e)) {
            alert(fist->attacker, until(r.fight_memory));
            alert(fist->victim, until(r.fight_memory));
        }
    }
    // Armed hostiles: whoever is near them is in danger (checked at the scan interval).
    if (r.alert_running && r.danger_range > 0 && tick_ % scan_ticks() == 0) {
        const std::uint64_t t = until(static_cast<float>(scan_ticks()) * dt_ * 2 + dt_);
        for (const PersonState& g : persons_.all()) {
            if (g.dead || g.injured || g.arrested || g.role != PersonRole::Gangster || !is_armed(g.id)) {
                continue;
            }
            if (const std::uint32_t gs = world_.slot(g.id); gs != World::kNoSlot) {
                alert_around(world_.position(gs), r.danger_range, t);
            }
        }
    }
}

void Simulation::update_behaviour() {
    update_alerts();
    // People who make civilians flee: civilians in range run from them.
    static thread_local std::vector<std::pair<ObjectId, Vec3>> sources;
    sources.clear();
    for (const PersonState& src : persons_.all()) {
        if (!src.civils_fleeing || src.dead || src.injured || src.arrested || src.civils_flee_range <= 0) {
            continue;
        }
        if (const std::uint32_t ss = world_.slot(src.id); ss != World::kNoSlot) {
            sources.emplace_back(src.id, world_.position(ss));
        }
    }
    for (const auto& [id, at] : sources) {
        scare_civilians(at, persons_.find(id)->civils_flee_range, id);
    }
    // Shots: civilians near whoever fired run from the shooter (**likely**; the police's
    // shots too, since a bystander cannot tell).
    if (setup_.gangsters.enabled && setup_.gangsters.shot_panic_range > 0) {
        for (const Event& e : events_) {
            if (const auto* shot = std::get_if<event::ShotFired>(&e)) {
                scare_civilians(shot->origin, setup_.gangsters.shot_panic_range, shot->shooter);
            }
        }
    }
    // The player's unit nearest a hunted person within `reach`, if any.
    const auto nearest_hunter = [&](Vec3 at, float reach) -> std::optional<Vec3> {
        std::optional<Vec3> best;
        float best_d = reach;
        for (const Mover& o : world_.movers()) {
            if (!is_player_unit(o.id) || o.vehicle) {
                continue;
            }
            const Vec3 q = world_.position(o.slot);
            if (const float d = distance_xy(at, q); d < best_d) {
                best_d = d;
                best = q;
            }
        }
        return best;
    };
    auto& people = persons_.all_mutable();
    for (PersonState& p : people) {
        if (p.hunted && (p.arrested || p.led_by || p.carried_by || p.dead || p.injured || p.gave_up > 0)) {
            p.hunted = false;
        }
        if (!p.fleeing && !p.resorting && !p.hunted) {
            continue;
        }
        Mover* m = world_.mover(p.id);
        if (p.hunted && !p.fleeing && m && free_to_run(*m) && (tick_ + p.id.value) % 10 == 0) {
            // It stopped where nobody followed: it runs again once the police come near.
            if (const auto hunter = nearest_hunter(world_.position(m->slot), kHuntedNotice)) {
                p.fleeing = true;
                p.resorting = false;
                p.flee_from = *hunter;
                p.flee_tries = 0;
                p.flee_retry = 0;
            }
        }
        if (!p.fleeing && !p.resorting) {
            continue;
        }
        const bool exiting = m && !m->actions.empty() && m->actions.front().type == Action::Type::LeaveVehicle;
        if (!m || p.dead || p.injured || (!exiting && !m->vehicle && !free_to_run(*m))) {
            p.fleeing = p.resorting = false;
            continue;
        }
        if (exiting || m->vehicle) {
            continue;
        }
        const bool running = !m->actions.empty() && m->actions.front().type == Action::Type::Flee;
        if (p.fleeing) {
            if (p.role == PersonRole::Squad) {
                p.fleeing = false;
                continue;
            }
            // Scripts (e.g. KREMP KREFFAlarm) call SetFleeing(true, false) so a civilian runs
            // along its own queued actions instead of walking. Do not hijack that queue with a
            // random flight.
            if (!p.flee_panic && !m->actions.empty()) {
                continue;
            }
            // A script can start flight and supply both the approach and the escape
            // path. Inserting a separate flight here sent suspects away, then back to
            // the start, and cleared their radar marker when that first run ended.
            const bool scripted = p.role == PersonRole::Gangster && m->object_path >= 0 &&
                                  std::ranges::any_of(m->actions, [&](const Action& a) {
                                      return a.type == Action::Type::FollowPath &&
                                             a.path == static_cast<std::uint32_t>(m->object_path);
                                  });
            // The oil rig script sets Fleeing, then supplies a move, turn and
            // jump. An automatic flight must not interrupt that sequence.
            const bool jumping = std::ranges::any_of(m->actions, [](const Action& a) {
                return a.type == Action::Type::Order && static_cast<OrderKind>(a.mode) == OrderKind::Jump;
            });
            // Montana flags its armed suspect as fleeing, then queues an approach
            // and a shot. Keep the marker without running away from the target.
            const bool shooting = p.role == PersonRole::Gangster &&
                                  p.behaviour == static_cast<std::int32_t>(GangsterBehaviour::CivilArmed) &&
                                  std::ranges::any_of(m->actions, [](const Action& a) {
                                      return a.type == Action::Type::Shoot;
                                  });
            // A barricaded suspect can be marked as fleeing before the script
            // places them at the door. Let the approach and crossing finish.
            const bool entering = p.role == PersonRole::Gangster &&
                                  std::ranges::any_of(m->actions, [](const Action& a) {
                                      return a.type == Action::Type::EnterHouse;
                                  });
            if (running || scripted || jumping || shooting || entering) {
                continue;
            }
            const float d = distance_xy(world_.position(m->slot), p.flee_from);
            const bool safe = d >= p.flee_range || p.flee_tries >= kMaxTries || (p.flee_on_path && p.flee_tries > 0);
            if (safe && p.hunted) {
                // Out of a getaway: it runs on, away from the nearest unit, while any is near.
                if (tick_ >= p.flee_retry) {
                    const Vec3 at = world_.position(m->slot);
                    if (const auto hunter = nearest_hunter(at, kHuntedReach)) {
                        p.flee_from = *hunter;
                        p.flee_tries = 0;
                        start_flight(p, *m);
                    } else {
                        calm_down(p, *m);
                    }
                }
            } else if (safe && p.role == PersonRole::Gangster && !p.flee_on_path && !p.arrested &&
                std::any_of(freeplay_.active_events.begin(), freeplay_.active_events.end(),
                            [&](const auto& event) { return event.target == p.id; })) {
                if (tick_ >= p.flee_retry) {
                    const Vec3 at = world_.position(m->slot);
                    p.flee_from = flee_danger(p, at, m->heading);
                    if (distance_xy(at, p.flee_from) >= p.flee_range)
                        p.flee_from = at - Vec3{std::cos(m->heading), std::sin(m->heading), 0};
                    p.flee_tries = 0;
                    start_flight(p, *m);
                }
            } else if (safe) {
                calm_down(p, *m);
            } else if (tick_ >= p.flee_retry) {
                start_flight(p, *m);
            }
        } else { // resorting: until it has nothing left to do on the way back
            const bool on_path = !m->actions.empty() && m->actions.front().type == Action::Type::FollowPath;
            if (!on_path) {
                p.resorting = false;
            }
        }
    }
}

} // namespace oe::sim
