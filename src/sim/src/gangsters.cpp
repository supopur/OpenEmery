// Gangster behaviours and the active shooter (docs/sim.md "Gangsters and crowds"; rules in
// gangsters.hpp, research in docs/legacy/behaviour.md "Gangsters").
//
// Every GangsterRules::scan_interval each gangster whose behaviour attacks looks for a target
// it can see and pushes an attack (Shoot, FistFight, Throw) before what it was doing, so a walk
// or a path resumes afterwards; the violence actions do the rest (violence.cpp: range, aim,
// accuracy, hits). The target is what scripts read as GetAimTargetID while it lasts. Gangsters
// whose behaviour is civilian-like (CivilArmed, CivilUnarmed) start nothing: scripts make them
// flee or fight. Crowds are in crowds.cpp.
#include "oe/sim/simulation.hpp"

#include "oe/sim/queries.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace oe::sim {
namespace {

using GB = GangsterBehaviour;

constexpr std::int32_t kPersonTypePsychologist = 9; // legacy PT_PSYCHOLOGIST
constexpr std::size_t kCandidates = 24;             // nearest persons looked at per search
constexpr int kSightChecks = 8;                      // line-of-sight tests per search, at most
constexpr float kScanInset = 10;                     // the autonomous scan looks this far inside the range

bool is_attack(Action::Type t) {
    return t == Action::Type::Shoot || t == Action::Type::FistFight || t == Action::Type::Throw;
}

// What a gangster drops for a fight (it resumes afterwards): walking, waiting, standing about.
// Anything else (a script's order: entering a car, an arrest, a command, fleeing) goes on.
bool interruptible(Action::Type t) {
    return t == Action::Type::Move || t == Action::Type::FollowPath || t == Action::Type::Wait ||
           t == Action::Type::TurnTo || t == Action::Type::SwitchAnim;
}

bool is_weapon(std::uint32_t equipment) {
    return equipment == model::kEquipPistol || equipment == model::kEquipRifle;
}

bool hostage(const PersonState& p) {
    return p.role == PersonRole::Civilian && p.behaviour == kBehaviourCivilianHostage;
}

// An indoor guard only sees people in the same building.
bool attackable(const Simulation& sim, const PersonState& p, ObjectId house = {}) {
    if (p.injured || p.dead || p.carried_by || p.led_by || p.arrested) {
        return false;
    }
    const auto* m = sim.world().mover(p.id);
    return m && m->house == house && !(sim.world().flags(m->slot) & (kHidden | kInVehicle | kUnplaced));
}

bool within_angle(float heading, Vec3 from, Vec3 to, float degrees) {
    if (degrees <= 0 || degrees >= 360) {
        return true;
    }
    const float off = std::abs(wrap_angle(heading_to(from, to) - heading));
    return off <= degrees * (kPi / 360.0f);
}

// The nearest person within `range` of `centre` that `wants` and `self` sees (a line of sight
// from `eye`); none if there is none. Sight is tested on the nearest few only.
template <class Wants>
ObjectId find_target(const Simulation& sim, ObjectId self, Vec3 eye, Vec3 centre, float range,
                     bool need_sight, const Wants& wants) {
    static thread_local std::vector<QueryHit> found;
    QueryFilter filter;
    filter.kinds = kQueryPersons;
    filter.exclude = self;
    query_nearest(sim.world(), centre, range, filter, kCandidates, found);
    const auto house = sim.world().mover(self)->house;
    const CombatState& cs = sim.world().combat(self);
    int checks = 0;
    for (const QueryHit& hit : found) {
        const PersonState* o = sim.persons().find(hit.id);
        if (!o || !attackable(sim, *o, house) || !wants(*o)) {
            continue;
        }
        if (!cs.shoot_at_psychologist) {
            if (const model::UnitPrototype* u = sim.unit(o->id); u && u->type == kPersonTypePsychologist) {
                continue;
            }
        }
        const Vec3 at = sim.world().position(sim.world().slot(o->id));
        if (need_sight) {
            if (++checks > kSightChecks) {
                break;
            }
            if (!line_of_sight(sim.world(), eye, at)) {
                continue;
            }
        }
        return o->id;
    }
    return kNoObject;
}

} // namespace

// --- NpcState --------------------------------------------------------------------------

const Crowd* NpcState::crowd(std::int32_t id) const {
    const auto it = std::lower_bound(crowds.begin(), crowds.end(), id,
                                     [](const Crowd& c, std::int32_t v) { return c.id < v; });
    return it != crowds.end() && it->id == id ? &*it : nullptr;
}

Crowd* NpcState::crowd(std::int32_t id) {
    return const_cast<Crowd*>(static_cast<const NpcState&>(*this).crowd(id));
}

std::int32_t NpcState::crowd_of(ObjectId person) const {
    for (const Crowd& c : crowds) {
        if (std::binary_search(c.members.begin(), c.members.end(), person)) {
            return c.id;
        }
    }
    return 0;
}

const ActiveShooter* NpcState::shooter(ObjectId id) const {
    const auto it = std::lower_bound(shooters.begin(), shooters.end(), id,
                                     [](const ActiveShooter& s, ObjectId v) { return s.id < v; });
    return it != shooters.end() && it->id == id ? &*it : nullptr;
}

ActiveShooter* NpcState::shooter(ObjectId id) {
    return const_cast<ActiveShooter*>(static_cast<const NpcState&>(*this).shooter(id));
}

// --- Queries ------------------------------------------------------------------------------

bool Simulation::is_hostile_gangster(const PersonState& p) const {
    if (p.role != PersonRole::Gangster) {
        return false;
    }
    switch (static_cast<GB>(p.behaviour)) {
    case GB::AttackAll:
    case GB::AttackSquad:
    case GB::GuardHostage:
    case GB::GuardPassage:
    case GB::ThrowStones:
    case GB::FistFight:
    case GB::AttackSquadSmart:
    case GB::ThrowMolotov: return true;
    case GB::CivilArmed:
    case GB::CivilUnarmed: return false;
    }
    return false;
}

// --- The tick -----------------------------------------------------------------------------

// `retarget`: a fight under way with someone else ends for this one (an active shooter turns to
// the nearest threat; a Shoot order keeps firing at its own target otherwise).
void Simulation::engage(Mover& m, const Action& attack, bool retarget) {
    // The AutoAttack hook; a thrown thing names no target, so the one aimed at is taken.
    const auto may = [&] {
        if (!hooks_.has(HookKind::AutoAttack)) return true;
        const ObjectId aim = attack.other ? attack.other : npc_.memory[m.id.value].last_target;
        const HookAttack how = attack.type == Action::Type::Shoot     ? HookAttack::Shoot
                               : attack.type == Action::Type::FistFight ? HookAttack::Fists
                                                                        : HookAttack::Throw;
        return hook_allows_attack(m.id, aim, how);
    };
    if (m.actions.empty()) {
        if (!may()) return;
        push_action(m.id, attack, ActionInsert::Append);
        npc_.memory[m.id.value].engaged = true;
        return;
    }
    const Action& current = m.actions.front();
    if (retarget && is_attack(current.type) && current.type == attack.type && current.other != attack.other) {
        if (!may()) return;
        finish_action(m, false);
        push_action(m.id, attack, ActionInsert::Insert);
        npc_.memory[m.id.value].engaged = true;
        return;
    }
    const Action::Type front = current.type;
    if (is_attack(front) || !interruptible(front) || !may()) {
        return; // a fight is under way, or a script's order
    }
    push_action(m.id, attack, ActionInsert::Insert);
    npc_.memory[m.id.value].engaged = true;
}

void Simulation::update_gangsters() {
    const GangsterRules& r = setup_.gangsters;
    if (!r.enabled) {
        return;
    }
    const auto every =
        std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::lround(r.scan_interval / base_dt_)));
    // Active shooters that are done: down, arrested or gone.
    for (std::size_t i = 0; i < npc_.shooters.size();) {
        const ActiveShooter& s = npc_.shooters[i];
        const PersonState* p = persons_.find(s.id);
        std::int32_t reason = 0;
        if (!p || !world_.exists(s.id)) {
            reason = 3;
        } else if (p->injured || p->dead) {
            reason = 1;
        } else if (p->arrested) {
            reason = 2;
        }
        if (reason != 0) {
            world_.events().raise({"ActiveShooterStopped", s.id, {}, reason, s.victims, 0.0f, {}, 0});
            npc_.shooters.erase(npc_.shooters.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++i;
    }
    // Those that stopped being hostile (made civilians, calmed) end the fight they started.
    for (auto& [id, mem] : npc_.memory) {
        if (!mem.engaged) {
            continue;
        }
        const PersonState* p = persons_.find(ObjectId{id});
        if ((p && is_hostile_gangster(*p) && mem.behaviour_set) || npc_.shooter(ObjectId{id})) {
            continue; // still at it (an active shooter has its own rules)
        }
        mem.engaged = false;
        Mover* m = world_.mover(ObjectId{id});
        if (m && !m->actions.empty() && is_attack(m->actions.front().type)) {
            finish_action(*m, false);
        }
    }
    // Spread over the ticks: each looks once every `every` ticks.
    for (PersonState& p : persons_.all_mutable()) {
        if (!is_hostile_gangster(p) || (tick_ + p.id.value) % every != 0 || npc_.shooter(p.id)) {
            continue;
        }
        const auto mem = npc_.memory.find(p.id.value);
        if (mem == npc_.memory.end() || !mem->second.behaviour_set) {
            continue;
        }
        Mover* m = world_.mover(p.id);
        const auto behaviour = static_cast<GB>(p.behaviour);
        const bool guard = behaviour == GB::GuardHostage || behaviour == GB::GuardPassage;
        if (!m || m->vehicle_like() || !attackable(*this, p, guard ? m->house : kNoObject)) {
            continue;
        }
        gangster_step(p, *m, mem->second, every);
    }
    for (ActiveShooter& s : npc_.shooters) {
        if ((tick_ + s.id.value) % every == 0) {
            shooter_step(s, every);
        }
    }
    update_crowds();
    if (tick_ % 256 == 0) { // forget the gone
        std::erase_if(npc_.memory, [&](const auto& kv) { return !world_.exists(ObjectId{kv.first}); });
    }
}

void Simulation::gangster_step(PersonState& p, Mover& m, GangsterMemory& mem, std::uint64_t every) {
    const GangsterRules& r = setup_.gangsters;
    const auto b = static_cast<GB>(p.behaviour);
    const Vec3 pos = world_.position(m.slot);
    if (p.fleeing) return; // a scripted approach can still be outside the door
    if ((b == GB::GuardHostage || b == GB::GuardPassage) && !mem.has_post) {
        mem.post = pos; // where it stood when it got the behaviour (or its role)
        mem.has_post = true;
    }
    const ShotStats st = shot_stats(p.id);
    const CombatState& cs = world_.combat(p.id);
    const bool squad_only = b != GB::AttackAll;
    auto enemy = [&](const PersonState& o) {
        if (o.role == PersonRole::Squad) {
            return true;
        }
        return !squad_only && o.role == PersonRole::Civilian && !hostage(o);
    };
    // How far it looks, and from where.
    Vec3 centre = pos;
    float range = r.sight_range;
    bool sight = true;
    switch (b) {
    case GB::AttackSquadSmart: range = std::min(r.sight_range, st.range); break;
    case GB::GuardHostage:
    case GB::GuardPassage:
        centre = mem.post;
        range = r.guard_range;
        break;
    case GB::FistFight:
    case GB::ThrowStones: range = r.melee_range; break;
    case GB::ThrowMolotov: range = r.molotov_range; break;
    default: break;
    }
    // Only the autonomous gangster scan has the inset. Scripted shoot
    // orders retain their own approach and line-of-sight decisions.
    const auto in_reach = [&](const PersonState& candidate) {
        if (b == GB::FistFight || b == GB::ThrowStones || b == GB::ThrowMolotov) return true;
        const Vec3 delta = world_.position(world_.slot(candidate.id)) - pos;
        return std::hypot(delta.x, delta.y, delta.z) <= st.range - kScanInset;
    };
    // The primary target comes first, whoever it is (SetPrimaryTarget), if it can be seen.
    ObjectId target;
    if (cs.primary_target) {
        if (const PersonState* o = persons_.find(cs.primary_target);
            o && attackable(*this, *o, m.house) && in_reach(*o)) {
            const Vec3 at = world_.position(world_.slot(o->id));
            if (distance_xy(centre, at) <= range && line_of_sight(world_, pos, at)) {
                target = o->id;
            }
        }
    }
    if (!target) {
        target = find_target(*this, p.id, pos, centre, range, sight, [&](const PersonState& candidate) {
            return enemy(candidate) && in_reach(candidate);
        });
    }
    // A guard shoots only what its gun reaches from where it stands.
    if (target && (b == GB::GuardHostage || b == GB::GuardPassage) &&
        distance_xy(pos, world_.position(world_.slot(target))) > st.range) {
        target = kNoObject;
    }
    // A brawl: with nobody of the squad near, a fist fighter hits another member of its crowd.
    const std::int32_t crowd_id = npc_.crowd_of(p.id);
    const Crowd* crowd = crowd_id ? npc_.crowd(crowd_id) : nullptr;
    if (!target && b == GB::FistFight && crowd && crowd->brawl) {
        target = find_target(*this, p.id, pos, pos, r.brawl_range, false, [&](const PersonState& o) {
            return std::binary_search(crowd->members.begin(), crowd->members.end(), o.id);
        });
    }
    // A molotov thrower prefers the squad's vehicles.
    ObjectId car;
    if (b == GB::ThrowMolotov) {
        static thread_local std::vector<QueryHit> cars;
        QueryFilter filter;
        filter.kinds = kQueryVehicles;
        query_nearest(world_, pos, r.molotov_range, filter, 8, cars);
        for (const QueryHit& hit : cars) {
            const std::uint32_t vs = world_.slot(hit.id);
            if (world_.owner(vs) != kNoPlayer && line_of_sight(world_, pos, world_.position(vs))) {
                car = hit.id;
                break;
            }
        }
    }
    const ObjectId aim = car ? car : target;
    mem.last_target = aim;
    if (!aim) {
        // Nothing to fight: a guard goes back to its post.
        if ((b == GB::GuardHostage || b == GB::GuardPassage) && m.actions.empty() &&
            distance_xy(pos, mem.post) > r.guard_leash) {
            Action a;
            a.type = Action::Type::Move;
            a.target = mem.post;
            push_action(m.id, a, ActionInsert::Append);
        }
        return;
    }
    CombatState& ecs = world_.edit_combat(p.id);
    ecs.aim_target = aim;
    ecs.aim_until = tick_ + every + 2;
    const Vec3 at = world_.position(world_.slot(aim));
    // An attacker makes the civilians around run (unless a script said not to).
    if (r.civils_flee_attackers && !p.civils_fleeing && mem.civils_fleeing != 0 && p.civils_flee_range > 0) {
        scare_civilians(pos, p.civils_flee_range, p.id);
    }
    // A smart one that is hurt backs off out of the target's reach.
    if (b == GB::AttackSquadSmart && p.health < r.smart_backoff_health * p.max_health && !m.vehicle) {
        p.fleeing = true;
        p.flee_from = at;
        p.flee_range = st.range;
        p.flee_tries = 0;
        p.flee_retry = 0;
        p.resorting = false;
        return;
    }
    Action a;
    switch (b) {
    case GB::FistFight:
        if (is_weapon(m.equipment)) {
            m.equipment = 0; // fists
        }
        a.type = Action::Type::FistFight;
        a.other = aim;
        break;
    case GB::ThrowStones:
    case GB::ThrowMolotov: {
        if (tick_ < mem.next_throw) {
            return;
        }
        const bool molotov = b == GB::ThrowMolotov;
        a.type = Action::Type::Throw;
        a.target = at;
        a.mode = static_cast<std::uint8_t>(molotov ? ThrowKind::Molotov : ThrowKind::Stone);
        float interval = molotov ? r.molotov_interval : r.stone_interval;
        if (molotov && crowd) {
            if (crowd->molotov_interval > 0) {
                interval = crowd->molotov_interval;
            }
            if (random01() >= crowd->molotov_fire_chance) {
                a.power = -1; // it does not catch (violence.cpp: no heat)
            }
        }
        mem.next_throw = tick_ + static_cast<std::uint64_t>(std::ceil(std::max(0.0f, interval) / base_dt_));
        break;
    }
    default: // the shooters
        a.type = Action::Type::Shoot;
        a.other = aim;
        break;
    }
    engage(m, a);
}

// --- The active shooter -----------------------------------------------------------------------

void Simulation::set_active_shooter(PersonState& p, Mover* m, bool on, float radius) {
    ActiveShooter* s = npc_.shooter(p.id);
    if (!on) {
        if (s) {
            world_.events().raise({"ActiveShooterStopped", p.id, {}, 0, s->victims, 0.0f, {}, 0});
            std::erase_if(npc_.shooters, [&](const ActiveShooter& x) { return x.id == p.id; });
        }
        return;
    }
    if (!s) {
        ActiveShooter n;
        n.id = p.id;
        const auto it = std::lower_bound(npc_.shooters.begin(), npc_.shooters.end(), p.id,
                                         [](const ActiveShooter& x, ObjectId v) { return x.id < v; });
        s = &*npc_.shooters.insert(it, n);
        world_.events().raise({"ActiveShooterStarted", p.id, {}, 0, 0, 0.0f, {}, 0});
    }
    s->radius = radius > 0 ? radius : 3000;
    s->state = ActiveShooter::State::Roaming;
    p.role = PersonRole::Gangster; // the police shoot back, the free play counts it, it can be arrested
    p.fleeing = false;
    p.resorting = false;
    if (m && !m->vehicle_like()) {
        arm(*m);
    }
}

void Simulation::shooter_step(ActiveShooter& s, std::uint64_t every) {
    const GangsterRules& r = setup_.gangsters;
    PersonState* p = persons_.find(s.id);
    Mover* m = world_.mover(s.id);
    if (!p || !m || s.state == ActiveShooter::State::Surrendered || !attackable(*this, *p) ||
        m->vehicle_like()) {
        return;
    }
    GangsterMemory& mem = npc_.memory[s.id.value];
    // The one it shot at last went down: a victim.
    if (mem.last_target) {
        if (const PersonState* v = persons_.find(mem.last_target); v && (v->injured || v->dead)) {
            ++s.victims;
            world_.events().raise({"ActiveShooterVictim", s.id, mem.last_target, s.victims, 0, 0.0f, {}, 0});
            mem.last_target = kNoObject;
        }
    }
    const Vec3 pos = world_.position(m->slot);
    const ShotStats st = shot_stats(s.id);
    // Whom it sees: the nearest civilian and squad member, the squad members in sight.
    static thread_local std::vector<QueryHit> found;
    QueryFilter filter;
    filter.kinds = kQueryPersons;
    filter.exclude = s.id;
    query_nearest(world_, pos, s.radius, filter, kCandidates, found);
    ObjectId civ, cop;
    Vec3 cop_at;
    float cop_d = 0;
    int squad_seen = 0, checks = 0;
    for (const QueryHit& hit : found) {
        const PersonState* o = persons_.find(hit.id);
        if (!o || !attackable(*this, *o) || hostage(*o) ||
            (o->role != PersonRole::Civilian && o->role != PersonRole::Squad)) {
            continue;
        }
        const bool squad = o->role == PersonRole::Squad;
        if (!squad && civ) {
            continue; // a nearer civilian is known
        }
        const Vec3 at = world_.position(world_.slot(o->id));
        if (!within_angle(m->heading, pos, at, s.sight_angle) &&
            distance_xy(pos, at) > r.shooter_threat_range) {
            continue;
        }
        if (++checks > kSightChecks * 2) {
            break;
        }
        if (!line_of_sight(world_, pos, at)) {
            continue;
        }
        if (squad) {
            ++squad_seen;
            if (!cop) {
                cop = o->id;
                cop_at = at;
                cop_d = std::sqrt(hit.distance_sq);
            }
        } else {
            civ = o->id;
        }
    }
    // Giving up: outnumbered or badly hurt, if it is one that gives up.
    if (s.surrender &&
        (squad_seen >= r.shooter_outnumbered || p->health < r.shooter_surrender_health * p->max_health)) {
        s.state = ActiveShooter::State::Surrendered;
        m->actions.clear();
        m->route.clear();
        m->next = 0;
        m->speed = 0;
        if (is_weapon(m->equipment)) {
            m->equipment = 0; // drops it
        }
        CombatState& cs = world_.edit_combat(s.id);
        cs.aiming = false;
        cs.aim_target = kNoObject;
        p->behaviour = static_cast<std::int32_t>(GB::CivilUnarmed); // starts nothing any more
        world_.events().raise({"ActiveShooterSurrendered", s.id, {}, s.victims, squad_seen, 0.0f, {}, 0});
        return;
    }
    // Cornered: it runs to cover out of the police's sight and holds there for a while.
    if (s.state == ActiveShooter::State::Roaming && squad_seen >= r.shooter_outnumbered && cop) {
        s.state = ActiveShooter::State::Holding;
        s.hold_until = tick_ + static_cast<std::uint64_t>(std::ceil(r.shooter_hold_time / base_dt_));
        Action a;
        a.type = Action::Type::Flee;
        a.target = cop_at;
        a.value = std::max(cop_d + 600.0f, 1200.0f);
        push_action(s.id, a, ActionInsert::NewList);
        world_.events().raise({"ActiveShooterCornered", s.id, cop, squad_seen, 0, 0.0f, {}, 0});
        return;
    }
    if (s.state == ActiveShooter::State::Holding && tick_ >= s.hold_until && squad_seen == 0) {
        s.state = ActiveShooter::State::Roaming;
    }
    // Whom it shoots: a squad member close by first, then civilians, then the squad.
    ObjectId target = (cop && cop_d <= r.shooter_threat_range) ? cop : civ ? civ : cop;
    if (target && s.state == ActiveShooter::State::Holding &&
        distance_xy(pos, world_.position(world_.slot(target))) > st.range) {
        target = kNoObject; // it does not leave its cover
    }
    if (target) {
        mem.last_target = target;
        CombatState& cs = world_.edit_combat(s.id);
        cs.aim_target = target;
        cs.aim_until = tick_ + every + 2;
        Action a;
        a.type = Action::Type::Shoot;
        a.other = target;
        engage(*m, a, true);
        if (r.civils_flee_attackers) {
            scare_civilians(pos, s.radius, s.id);
        }
        return;
    }
    if (s.state != ActiveShooter::State::Roaming || !m->actions.empty()) {
        return;
    }
    // Nobody in sight: it walks towards the people it knows are near, else on at random.
    QueryFilter people;
    people.kinds = kQueryPersons;
    people.exclude = s.id;
    query_nearest(world_, pos, s.radius * 2, people, kCandidates, found);
    std::optional<Vec3> to;
    for (const QueryHit& hit : found) {
        const PersonState* o = persons_.find(hit.id);
        if (o && o->role == PersonRole::Civilian && attackable(*this, *o) && !hostage(*o)) {
            to = world_.position(world_.slot(o->id));
            break;
        }
    }
    if (!to) {
        const float angle = random01() * 2 * kPi;
        to = pos + Vec3{std::cos(angle), std::sin(angle), 0} * r.shooter_roam_step;
        if (!grid_.empty()) {
            to = grid_.nearest_passable(m->params.mover_class, *to, 600);
        }
    }
    if (to) {
        Action a;
        a.type = Action::Type::Move;
        a.target = *to;
        push_action(s.id, a, ActionInsert::Append);
    }
}

} // namespace oe::sim
