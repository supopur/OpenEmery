// Violence: shots, fists, thrown things, aiming (docs/sim.md, "Violence"; rules in
// violence.hpp). A shot is a ray resolved in the tick it is fired: cheap, and fast enough
// that the bullet's travel time is only reported. Hits hurt persons through PersonSystem::hurt
// (the same as cmd::HurtPerson); a molotov ignites through the fire system.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace oe::sim {
namespace {

constexpr std::int32_t kPersonTypePsychologist = 9; // legacy PT_PSYCHOLOGIST

bool is_weapon(std::uint32_t equipment) {
    return equipment == model::kEquipPistol || equipment == model::kEquipRifle;
}

// Enters a circle (centre c, radius r) on the ground at distance t along the ray from o
// (unit direction d): false if it misses, or starts inside it.
bool ray_circle(Vec3 o, Vec3 d, Vec3 c, float r, float& t) {
    const float ox = c.x - o.x, oy = c.y - o.y;
    const float tca = ox * d.x + oy * d.y;
    const float d2 = ox * ox + oy * oy - tca * tca;
    if (d2 > r * r) {
        return false;
    }
    const float t0 = tca - std::sqrt(r * r - d2);
    if (t0 < 0) {
        return false; // behind the shooter, or the shooter is inside
    }
    t = t0;
    return true;
}

} // namespace

// --- Queries ------------------------------------------------------------------------

Simulation::ShotStats Simulation::shot_stats(ObjectId shooter) const {
    const CombatRules& r = setup_.combat;
    const CombatState& cs = world_.combat(shooter);
    const model::UnitPrototype* u = unit(shooter);
    const model::CombatStats* p = u ? &u->combat : nullptr;
    const Mover* m = world_.mover(shooter);
    const bool rifle = (m && m->equipment == model::kEquipRifle) || cs.has_rifle;
    auto pick = [](float own, float proto, float fallback) {
        return own > 0 ? own : proto > 0 ? proto : fallback;
    };
    ShotStats s;
    s.range = pick(cs.range, p ? p->range : 0, r.range * (rifle ? r.rifle_range_factor : 1.0f));
    s.power = pick(cs.power, p ? p->power : 0, r.power * (rifle ? r.rifle_power_factor : 1.0f));
    s.interval = pick(cs.interval, p ? p->interval : 0, r.interval);
    s.accuracy = cs.accuracy >= 0 ? cs.accuracy
                 : (p && p->accuracy >= 0) ? p->accuracy
                                           : std::min(1.0f, r.accuracy + (rifle ? r.rifle_accuracy_bonus : 0.0f));
    return s;
}

ObjectId Simulation::aim_target(ObjectId shooter) const {
    const CombatState& cs = world_.combat(shooter);
    if (!cs.aim_target || cs.aim_until < tick_ || !world_.exists(cs.aim_target)) {
        return kNoObject;
    }
    if (const PersonState* t = persons_.find(cs.aim_target); t && t->injured) {
        return kNoObject;
    }
    return cs.aim_target;
}

bool Simulation::is_aiming(ObjectId person) const {
    const PersonState* p = persons_.find(person);
    return p && !p->injured && world_.combat(person).aiming;
}

std::optional<Vec3> Simulation::throw_position(ObjectId person, Vec3 target) const {
    const std::uint32_t s = world_.slot(person);
    if (s == World::kNoSlot) {
        return std::nullopt;
    }
    const Vec3 pos = world_.position(s);
    const float range = setup_.combat.throw_range;
    const float d = distance_xy(pos, target);
    if (d <= range) {
        return std::nullopt;
    }
    Vec3 spot = target + (pos - target) * (range * 0.9f / d);
    spot.z = ground_height(spot.x, spot.y);
    return spot;
}

bool Simulation::is_armed(ObjectId person) const {
    const Mover* m = world_.mover(person);
    if (!m || m->vehicle_like()) {
        return false;
    }
    if (is_weapon(m->equipment)) {
        return true;
    }
    const PersonState* p = persons_.find(person);
    return p && p->role == PersonRole::Gangster && m->equipment == 0;
}

// --- Commands -----------------------------------------------------------------------

bool Simulation::apply_violence(const CommandMessage& msg) {
    using ViolenceCommands =
        CommandSet<cmd::EquipWeapon, cmd::Shoot, cmd::FistFight, cmd::ThrowAction, cmd::AimAction, cmd::SetCombat>;
    return ViolenceCommands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (!ViolenceCommands::contains<T>) {
                return false;
            } else {
                auto reject = [&](std::string why) {
                    events_.push_back(event::CommandRejected{
                        msg.issuer, static_cast<std::uint8_t>(msg.command.index()), std::move(why)});
                };
                auto check_person = [&](ObjectId id) {
                    std::string reason;
                    if (!allowed(msg.issuer, id, reason)) {
                        reject(reason);
                        return false;
                    }
                    const Mover* m = world_.mover(id);
                    if (!m || m->vehicle_like() || !persons_.find(id)) {
                        reject("only a person can do this");
                        return false;
                    }
                    return true;
                };
                auto action = [](Action::Type t) {
                    Action a;
                    a.type = t;
                    return a;
                };
                if constexpr (std::is_same_v<T, cmd::EquipWeapon>) {
                    if (check_person(c.person)) {
                        Action a = action(Action::Type::EquipWeapon);
                        a.mode = c.draw ? 1 : 0;
                        push_action(c.person, a, c.insert);
                    }
                } else if constexpr (std::is_same_v<T, cmd::Shoot>) {
                    if (check_person(c.person)) {
                        if (!world_.exists(c.target) || c.target == c.person) {
                            reject("nothing to shoot at");
                        } else {
                            Action a = action(Action::Type::Shoot);
                            a.other = c.target;
                            push_action(c.person, a, c.insert);
                        }
                    }
                } else if constexpr (std::is_same_v<T, cmd::FistFight>) {
                    if (check_person(c.person)) {
                        if (!persons_.find(c.target) || c.target == c.person) {
                            reject("a person fights another person");
                        } else {
                            Action a = action(Action::Type::FistFight);
                            a.other = c.target;
                            a.mode = c.to_the_end ? 1 : 0;
                            push_action(c.person, a, c.insert);
                        }
                    }
                } else if constexpr (std::is_same_v<T, cmd::ThrowAction>) {
                    if (check_person(c.person)) {
                        Action a = action(Action::Type::Throw);
                        a.target = c.point;
                        a.mode = static_cast<std::uint8_t>(c.kind);
                        a.power = std::max(0.0f, c.power);
                        a.radius = std::max(0.0f, c.radius);
                        push_action(c.person, a, c.insert);
                    }
                } else if constexpr (std::is_same_v<T, cmd::AimAction>) {
                    if (check_person(c.person)) {
                        push_action(c.person, action(c.end ? Action::Type::AimEnd : Action::Type::PrepareAim),
                                    c.insert);
                    }
                } else if constexpr (std::is_same_v<T, cmd::SetCombat>) {
                    if (msg.issuer != kSystemPlayer) {
                        reject("only the game may do this");
                    } else if (!world_.exists(c.object) || !std::isfinite(c.value)) {
                        reject("no such object");
                    } else {
                        CombatState& s = world_.edit_combat(c.object);
                        const float v = c.value;
                        switch (c.what) {
                        case CombatValue::Range: s.range = std::max(0.0f, v); break;
                        case CombatValue::Power: s.power = std::max(0.0f, v); break;
                        case CombatValue::Interval: s.interval = std::max(0.0f, v); break;
                        case CombatValue::Accuracy: s.accuracy = v < 0 ? -1.0f : std::min(v, 1.0f); break;
                        case CombatValue::StoneLife: s.stone_life = std::max(0.0f, v); break;
                        case CombatValue::ShootAtPsychologist: s.shoot_at_psychologist = v != 0; break;
                        case CombatValue::AutoTarget: s.auto_target = v != 0; break;
                        case CombatValue::AutoShoot: s.auto_shoot = v != 0; break;
                        case CombatValue::Rifle: s.has_rifle = v != 0; break;
                        case CombatValue::PrimaryTarget: s.primary_target = c.target; break;
                        }
                    }
                }
                return true;
            }
        },
        msg.command, false);
}

// --- Actions ------------------------------------------------------------------------

void Simulation::face(Mover& m, Vec3 at) {
    m.speed = 0;
    m.heading = heading_to(world_.position(m.slot), at);
    world_.set_rotation(m.slot, rotation_z(m.heading));
    world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
}

void Simulation::arm(Mover& m) {
    if (is_weapon(m.equipment)) {
        return;
    }
    if (hose_of(m.id)) {
        disconnect_hose(m.id);
    }
    m.equipment = model::kEquipPistol;
}

bool Simulation::start_violence(Mover& m, Action& a) {
    if (m.vehicle_like()) {
        return false;
    }
    const CombatRules& r = setup_.combat;
    const Vec3 pos = world_.position(m.slot);
    switch (a.type) {
    case Action::Type::EquipWeapon:
    case Action::Type::PrepareAim:
    case Action::Type::AimEnd: return true;
    case Action::Type::Shoot: {
        const std::uint32_t ts = world_.slot(a.other);
        if (ts == World::kNoSlot || a.other == m.id) {
            return false;
        }
        if (const PersonState* t = persons_.find(a.other); t && t->injured) {
            return false;
        }
        arm(m);
        const bool aiming = world_.combat(m.id).aiming;
        a.timer = aiming ? 0.0f : r.aim_time;
        const Vec3 tp = world_.position(ts);
        const ShotStats st = shot_stats(m.id);
        if (distance_xy(pos, tp) > st.range) {
            if (aiming) {
                return false; // a rifleman holds its place
            }
            const Vec3 spot = approach_point(a.other, pos, st.range * 0.8f);
            return plan_walk(m, pos, spot) || plan_walk(m, pos, tp);
        }
        return true;
    }
    case Action::Type::FistFight: {
        const std::uint32_t ts = world_.slot(a.other);
        const PersonState* t = persons_.find(a.other);
        if (ts == World::kNoSlot || a.other == m.id || !t || t->injured) {
            return false;
        }
        if (a.phase == 0) {
            a.rounds = r.fist_rounds;
            a.timer = 0;
        }
        const Vec3 tp = world_.position(ts);
        if (distance_xy(pos, tp) > r.fist_reach) {
            const Vec3 spot = approach_point(a.other, pos, r.fist_reach * 0.6f);
            return plan_walk(m, pos, spot) || plan_walk(m, pos, tp);
        }
        return true;
    }
    case Action::Type::Throw: {
        if (a.phase == 0) {
            a.timer = r.throw_time;
        }
        if (const auto spot = throw_position(m.id, a.target)) {
            return plan_walk(m, pos, *spot);
        }
        return true;
    }
    default: return false;
    }
}

void Simulation::violence_step(Mover& m, Action& a) {
    switch (a.type) {
    case Action::Type::EquipWeapon:
        if (a.mode != 0) {
            arm(m);
        } else {
            if (is_weapon(m.equipment)) {
                m.equipment = 0;
            }
            if (world_.combat(m.id).aiming) {
                world_.edit_combat(m.id).aiming = false;
            }
        }
        finish_action(m, true);
        break;
    case Action::Type::PrepareAim:
        if (a.phase == 0) {
            a.phase = 1;
            a.timer = setup_.combat.aim_time;
        }
        a.timer -= dt_;
        if (a.timer <= 0) {
            world_.edit_combat(m.id).aiming = true;
            finish_action(m, true);
        }
        break;
    case Action::Type::AimEnd:
        if (world_.combat(m.id).aiming) {
            world_.edit_combat(m.id).aiming = false;
        }
        finish_action(m, true);
        break;
    case Action::Type::Shoot: shoot_step(m, a); break;
    case Action::Type::FistFight: fist_step(m, a); break;
    case Action::Type::Throw: throw_step(m, a); break;
    default: finish_action(m, false); break;
    }
}

void Simulation::shoot_step(Mover& m, Action& a) {
    if (m.next < m.route.size()) { // still walking into range
        if (!walk(m, 1)) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    const std::uint32_t ts = world_.slot(a.other);
    if (ts == World::kNoSlot) {
        finish_action(m, false);
        return;
    }
    if (const PersonState* t = persons_.find(a.other); t && t->injured) {
        finish_action(m, true); // it is down: done
        return;
    }
    const Vec3 pos = world_.position(m.slot), tp = world_.position(ts);
    const ShotStats st = shot_stats(m.id);
    CombatState& cs = world_.edit_combat(m.id);
    if (distance_xy(pos, tp) > st.range * 1.05f) {
        if (cs.aiming || ++a.tries > 3) {
            finish_action(m, false);
        } else {
            a.started = false; // walk into range again
        }
        return;
    }
    face(m, tp);
    cs.aim_target = a.other;
    cs.aim_until = tick_ + 2;
    if (a.timer > 0) {
        a.timer -= dt_;
        return;
    }
    if (tick_ < cs.next_shot_tick) {
        return; // the rate of fire
    }
    fire_shot(m.id, pos, a.other, tp, st);
    finish_action(m, true);
}

void Simulation::fist_step(Mover& m, Action& a) {
    if (m.next < m.route.size()) {
        if (!walk(m, 1)) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    a.phase = 1;
    const CombatRules& r = setup_.combat;
    const std::uint32_t ts = world_.slot(a.other);
    const PersonState* t = persons_.find(a.other);
    if (ts == World::kNoSlot || !t) {
        finish_action(m, false);
        return;
    }
    if (t->injured) {
        finish_action(m, true);
        return;
    }
    const Vec3 pos = world_.position(m.slot), tp = world_.position(ts);
    if (distance_xy(pos, tp) > r.fist_reach * 1.5f) {
        if (++a.tries > 3) {
            finish_action(m, false);
        } else {
            a.started = false; // follow it
        }
        return;
    }
    face(m, tp);
    if (a.timer > 0) {
        a.timer -= dt_;
        return;
    }
    persons_.hurt(a.other, InjuryReason::Unknown, r.fist_power, person_events_);
    events_.push_back(event::FistHit{m.id, a.other});
    a.timer = r.fist_interval;
    if (a.mode == 0 && --a.rounds <= 0) {
        finish_action(m, true);
    }
}

void Simulation::throw_step(Mover& m, Action& a) {
    if (m.next < m.route.size()) {
        if (!walk(m, 1)) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    a.phase = 1;
    const CombatRules& r = setup_.combat;
    face(m, a.target);
    if (a.timer > 0) {
        a.timer -= dt_;
        return;
    }
    const Vec3 point = a.target;
    const auto kind = static_cast<ThrowKind>(a.mode);
    switch (kind) {
    case ThrowKind::Stone: {
        const float damage = a.power > 0 ? a.power : r.stone_power;
        for (const PersonState& p : persons_.all()) {
            const std::uint32_t ps = world_.slot(p.id);
            if (ps == World::kNoSlot || p.id == m.id || p.injured ||
                (world_.flags(ps) & (kHidden | kInVehicle | kInHouse))) {
                continue;
            }
            if (distance_xy(world_.position(ps), point) <= r.stone_radius + r.body_radius) {
                persons_.hurt(p.id, InjuryReason::Unknown, damage, person_events_);
            }
        }
        break;
    }
    case ThrowKind::Molotov: {
        const float radius = a.radius > 0 ? a.radius : r.molotov_radius;
        // A negative power: a molotov that did not catch (a crowd's ChanceMolotovFire, crowds.cpp).
        const float heat = a.power > 0 ? a.power : 1000.0f;
        for (std::uint32_t s = 0; a.power >= 0 && s < world_.size(); ++s) {
            if (world_.flags(s) & (kHidden | kInVehicle)) {
                continue;
            }
            const float reach = radius + std::max(world_.radius_xy(s), 0.0f);
            if (distance_xy(world_.position(s), point) <= reach) {
                fire_.ignite(world_, world_.id(s), kNoFire, heat, fire_events_);
            }
        }
        break;
    }
    case ThrowKind::Grenade:
        if (m.equipment == model::kEquipFlashGrenade) {
            m.equipment = 0; // used up (the flash itself has no effect yet)
        }
        break;
    }
    events_.push_back(event::ThingThrown{m.id, kind, point});
    finish_action(m, true);
}

// --- Shots --------------------------------------------------------------------------

void Simulation::fire_shot(ObjectId shooter, Vec3 origin, ObjectId target, Vec3 aim, const ShotStats& st) {
    const CombatRules& r = setup_.combat;
    world_.edit_combat(shooter).next_shot_tick =
        tick_ + std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::ceil(st.interval / dt_)));
    Vec3 to = aim - origin;
    to.z = 0;
    const float dist = length_xy(to);
    Vec3 dir = dist > 1e-3f ? to * (1 / dist) : Vec3{1, 0, 0};
    ObjectId hit;
    float hit_t = std::max(st.range, dist + 1);
    if (r.instant_hits) {
        hit = target;
        hit_t = dist;
    } else {
        const float spread = (1 - std::clamp(st.accuracy, 0.0f, 1.0f)) * r.max_spread;
        const float err = (random01() - random01()) * spread;
        const float c = std::cos(err), s = std::sin(err);
        dir = {dir.x * c - dir.y * s, dir.x * s + dir.y * c, 0};
        for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
            const ObjectId id = world_.id(slot);
            if (id == shooter || (world_.flags(slot) & (kHidden | kInVehicle | kInHouse))) {
                continue;
            }
            float radius;
            if (world_.kind(slot) == ObjectKind::Person) {
                radius = r.body_radius;
            } else {
                radius = world_.radius_xy(slot) > 0 ? world_.radius_xy(slot) : world_.radius(slot);
                if (id == target) {
                    radius = std::max(radius, r.body_radius);
                } else if (radius < r.block_radius) {
                    continue; // too small to stop a bullet
                }
            }
            float t = 0;
            if (!ray_circle(origin, dir, world_.position(slot), radius, t) || t >= hit_t) {
                continue;
            }
            if (world_.kind(slot) == ObjectKind::Person && id != target) {
                const PersonState* p = persons_.find(id);
                if (!p || p->injured || p->carried_by) {
                    continue; // lying down: the bullet passes over
                }
            }
            hit = id;
            hit_t = t;
        }
    }
    if (hit) {
        if (const PersonState* p = persons_.find(hit); p && !p->injured) {
            persons_.hurt(hit, InjuryReason::Shot, st.power, person_events_);
        }
    }
    Vec3 impact = origin + dir * hit_t;
    impact.z = aim.z;
    events_.push_back(event::ShotFired{shooter, target, hit, origin, impact,
                                       r.instant_hits || r.bullet_speed <= 0 ? 0.0f : hit_t / r.bullet_speed});
    if (r.return_fire) {
        for (const ObjectId victim : {target, hit}) {
            if (!victim || victim == shooter) {
                continue;
            }
            Mover* vm = world_.mover(victim);
            const PersonState* vp = persons_.find(victim);
            const PersonState* sp = persons_.find(shooter);
            const bool shooter_up = world_.exists(shooter) && (!sp || !sp->injured);
            if (vm && vp && !vp->injured && !vp->carried_by && !vm->vehicle && vm->actions.empty() &&
                shooter_up && is_armed(victim)) {
                Action a;
                a.type = Action::Type::Shoot;
                a.other = shooter;
                push_action(victim, a, ActionInsert::Append);
            }
        }
    }
}

// --- Units that fire by themselves -----------------------------------------------------

ObjectId Simulation::find_hostile(ObjectId shooter, const Mover& m, const ShotStats& st) const {
    const CombatState& cs = world_.combat(shooter);
    const PersonState* me = m.vehicle_like() ? nullptr : persons_.find(shooter);
    // Getaway cars belong to the criminals.
    const PersonRole mine = me ? me->role : PersonRole::Gangster;
    const bool hostile_known = mine == PersonRole::Gangster || mine == PersonRole::Squad;
    const PersonRole enemy = mine == PersonRole::Gangster ? PersonRole::Squad : PersonRole::Gangster;
    const Vec3 pos = world_.position(m.slot);
    const float range_sq = st.range * st.range;
    auto candidate = [&](const Mover& o) {
        if (o.id == shooter || o.vehicle_like() || (world_.flags(o.slot) & (kHidden | kInVehicle | kInHouse))) {
            return static_cast<const PersonState*>(nullptr);
        }
        const PersonState* p = persons_.find(o.id);
        if (!p || p->injured || p->carried_by || distance_sq_xy(pos, world_.position(o.slot)) > range_sq) {
            return static_cast<const PersonState*>(nullptr);
        }
        return p;
    };
    if (cs.primary_target) {
        if (const Mover* o = world_.mover(cs.primary_target); o && candidate(*o)) {
            return cs.primary_target;
        }
    }
    if (!hostile_known) {
        return kNoObject;
    }
    ObjectId best;
    float best_d = 1e30f;
    for (const Mover& o : world_.movers()) {
        const PersonState* p = candidate(o);
        if (!p || p->role != enemy) {
            continue;
        }
        if (!cs.shoot_at_psychologist) {
            const model::UnitPrototype* u = unit(o.id);
            if (u && u->type == kPersonTypePsychologist) {
                continue;
            }
        }
        const float d = distance_sq_xy(pos, world_.position(o.slot));
        if (d < best_d) {
            best_d = d;
            best = o.id;
        }
    }
    return best;
}

void Simulation::auto_combat() {
    const CombatRules& r = setup_.combat;
    const auto every = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::lround(r.scan_interval / dt_)));
    if (tick_ % every != 0) {
        return;
    }
    // People with a weapon in hand (or gangsters) that have nothing to do.
    for (Mover& m : world_.movers()) {
        if (m.vehicle_like() || m.vehicle || !m.actions.empty() || (world_.flags(m.slot) & kHidden)) {
            continue;
        }
        if (!is_weapon(m.equipment) && !is_armed(m.id)) {
            continue;
        }
        if (const PersonState* p = persons_.find(m.id); !p || p->injured || p->carried_by) {
            continue;
        }
        if (!world_.combat(m.id).auto_target) {
            continue;
        }
        const ObjectId target = find_hostile(m.id, m, shot_stats(m.id));
        if (!target) {
            continue;
        }
        CombatState& cs = world_.edit_combat(m.id);
        cs.aim_target = target;
        cs.aim_until = tick_ + every + 1;
        Action a;
        a.type = Action::Type::Shoot;
        a.other = target;
        push_action(m.id, a, ActionInsert::Append);
    }
    // Getaway cars with a rifle shoot out of the window by themselves.
    std::vector<ObjectId> cars;
    for (const auto& [id, cs] : world_.combat_states()) {
        if (cs.has_rifle && cs.auto_shoot) {
            cars.push_back(id);
        }
    }
    for (const ObjectId id : cars) {
        const Mover* v = world_.mover(id);
        if (!v || !v->vehicle_like() || (world_.flags(v->slot) & kHidden)) {
            continue;
        }
        const ShotStats st = shot_stats(id);
        const ObjectId target = find_hostile(id, *v, st);
        if (!target) {
            continue;
        }
        CombatState& cs = world_.edit_combat(id);
        cs.aim_target = target;
        cs.aim_until = tick_ + every + 1;
        if (tick_ >= cs.next_shot_tick) {
            fire_shot(id, world_.position(v->slot), target, world_.position(world_.slot(target)), st);
        }
    }
}

} // namespace oe::sim
