// Arrests, resisting and fist fights (docs/sim.md "Arrests and fights"; rules in arrest.hpp).
//
// An arrest walks up, rolls whether the suspect resists (only where a script gave it a
// resistance: the original's arrests always succeed), takes hold for the length of the `arrest`
// clip and then leads the suspect, who stands in front of the officer. Fist fights land a hit every
// CombatRules::fist_interval; the one hit turns to the attacker, may fight back and gives up when
// beaten. What a person does in all this is written to the snapshot (ObjectState::struggle) for
// the views' clips. Script events go on the bus (OEEvent): ArrestStarted, Arrested,
// ArrestResisted, ArrestFailed, GaveUp.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {

void raise(World& w, const char* name, ObjectId object, ObjectId other, std::int32_t user = 0) {
    w.events().raise({name, object, other, user, 0, 0.0f, {}, 0});
}

ObjectState* state_of(Snapshot& out, ObjectId id) {
    const auto it = std::lower_bound(out.objects.begin(), out.objects.end(), id,
                                     [](const ObjectState& o, ObjectId v) { return o.id < v; });
    return it != out.objects.end() && it->id == id ? &*it : nullptr;
}

// Keep a held person on the ground when the officer is on the ground, and at the officer's
// height when inside a building or elevated (such as in a turntable ladder basket).
float held_z(const Simulation& sim, const Mover& officer, Vec3 officer_pos, float at_x, float at_y) {
    if (officer.house || std::abs(officer_pos.z - sim.ground_height_near(officer_pos)) > 10.0f) {
        return officer_pos.z;
    }
    return sim.ground_height_near({at_x, at_y, officer_pos.z});
}

} // namespace

// --- Commands ----------------------------------------------------------------------

bool Simulation::apply_arrest(const CommandMessage& msg) {
    const auto* c = msg.command.get_if<cmd::SetArrestValue>();
    if (!c) {
        return false;
    }
    auto reject = [&](std::string why) {
        rejection_ = why;
        events_.push_back(
            event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()), std::move(why)});
    };
    PersonState* p = persons_.find(c->person);
    if (msg.issuer != kSystemPlayer) {
        reject("only the game may do this");
    } else if (!p || !std::isfinite(c->value)) {
        reject("not a person");
    } else {
        switch (c->what) {
        case ArrestValue::ResistChance: p->resist_chance = std::clamp(c->value, 0.0f, 1.0f); break;
        case ArrestValue::ResistModes:
            p->resist_modes =
                static_cast<std::uint8_t>(std::clamp(static_cast<int>(c->value), 0, static_cast<int>(kResistAny)));
            break;
        case ArrestValue::NextOutcome:
            p->next_outcome = static_cast<std::uint8_t>(
                std::clamp(static_cast<int>(c->value), 0, static_cast<int>(kArrestOutcomeCount) - 1));
            break;
        case ArrestValue::GiveUp:
            if (c->value > 0) {
                give_up(c->person, kNoObject, c->value);
            } else {
                p->gave_up = 0;
                p->beaten_by = kNoObject;
            }
            break;
        }
    }
    return true;
}

// --- Queries -----------------------------------------------------------------------

ObjectId Simulation::arresting_officer(ObjectId person) const {
    const PersonState* p = persons_.find(person);
    if (!p || p->led_by) {
        return kNoObject;
    }
    if (p->arrest_by) {
        return p->arrest_by;
    }
    // On the way: an arrest (not a link) at the front of an officer's queue, or behind the fight
    // the suspect started.
    for (const Mover& m : world_.movers()) {
        for (std::size_t i = 0; i < std::min<std::size_t>(2, m.actions.size()); ++i) {
            const Action& a = m.actions[i];
            if (a.type == Action::Type::Arrest && a.other == person && a.mode == 0) {
                return m.id;
            }
            if (a.type != Action::Type::FistFight) {
                break;
            }
        }
    }
    return kNoObject;
}

Struggle Simulation::struggle_of(ObjectId person, ObjectId* partner) const {
    if (partner) {
        *partner = kNoObject;
    }
    const PersonState* p = persons_.find(person);
    const Mover* m = world_.mover(person);
    if (!p || !m || p->injured) {
        return Struggle::None;
    }
    auto with = [&](ObjectId other, Struggle s) {
        if (partner) {
            *partner = other;
        }
        return s;
    };
    if (p->led_by) {
        return with(p->led_by, Struggle::Led);
    }
    if (p->arrest_by) {
        return with(p->arrest_by, Struggle::BeingArrested);
    }
    if (p->gave_up > 0) {
        return with(p->beaten_by, Struggle::GaveUp);
    }
    if (!m->actions.empty()) {
        const Action& a = m->actions.front();
        if (a.type == Action::Type::Arrest && a.started && a.phase == 1) {
            return with(a.other, Struggle::Arresting);
        }
        if (a.type == Action::Type::Arrest && a.started && a.phase == 2) {
            return with(a.other, Struggle::Shoved);
        }
        if (a.type == Action::Type::FistFight && a.started && a.phase == 2) {
            const bool striking = a.timer > setup_.combat.fist_interval - setup_.arrest.strike_time;
            return with(a.other, striking ? Struggle::FistStrike : Struggle::FistGuard);
        }
    }
    if (p->leading) {
        return with(p->leading, Struggle::Leading);
    }
    return Struggle::None;
}

// --- The arrest --------------------------------------------------------------------

Vec3 Simulation::hold_point(const Mover& officer) const {
    const ArrestRules& r = setup_.arrest;
    const Vec3 at = world_.position(officer.slot);
    const float c = std::cos(officer.heading), s = std::sin(officer.heading);
    const auto* held = officer.linked ? persons_.find(officer.linked) : nullptr;
    if (held && held->rescue_dog) {
        constexpr float side = 60; // at heel, clear of the handler's feet
        return {at.x - s * side, at.y + c * side, at.z};
    }
    return {at.x + c * r.hold_forward - s * r.hold_side, at.y + s * r.hold_forward + c * r.hold_side, at.z};
}

void Simulation::release_led(Mover& officer, bool free_person) {
    PersonState* me = persons_.find(officer.id);
    if (!me || !me->leading) {
        return;
    }
    const ObjectId pid = me->leading;
    me->leading = kNoObject;
    if (officer.linked == pid) {
        officer.linked = kNoObject;
    }
    if (PersonState* p = persons_.find(pid)) {
        p->led_by = kNoObject;
        if (free_person) {
            p->arrested = false;
        }
    }
    if (Mover* pm = world_.mover(pid)) {
        pm->speed = 0;
    }
}

ArrestOutcome Simulation::roll_resistance(PersonState& t, const Action& a) {
    const ArrestRules& r = setup_.arrest;
    const auto forced = static_cast<ArrestOutcome>(t.next_outcome);
    t.next_outcome = 0;
    if (!r.resistance || a.mode == 1 || t.gave_up > 0 || t.injured) {
        return ArrestOutcome::Comply;
    }
    if (forced != ArrestOutcome::Roll) {
        return forced;
    }
    float chance = t.resist_chance;
    std::uint8_t modes = t.resist_modes != 0 ? t.resist_modes : static_cast<std::uint8_t>(kResistAny);
    if (chance <= 0 && a.agent != 0 && r.fight_flag_resists) { // the legacy `fight` flag
        chance = 1;
        modes = kResistFight;
    }
    chance *= std::pow(std::clamp(r.resist_decay, 0.0f, 1.0f), static_cast<float>(a.rounds));
    if (chance <= 0 || random01() >= chance) { // no draw at all for those who never resist
        return ArrestOutcome::Comply;
    }
    ArrestOutcome picks[3];
    int n = 0;
    if (modes & kResistShove) {
        picks[n++] = ArrestOutcome::Shove;
    }
    if (modes & kResistFight) {
        picks[n++] = ArrestOutcome::Fight;
    }
    if (modes & kResistFlee) {
        picks[n++] = ArrestOutcome::Flee;
    }
    if (n == 0) {
        return ArrestOutcome::Comply;
    }
    return picks[std::min(n - 1, static_cast<int>(random01() * static_cast<float>(n)))];
}

void Simulation::arrest_failed(Mover& officer, ObjectId suspect, ArrestFail why) {
    if (PersonState* t = persons_.find(suspect); t && t->arrest_by == officer.id) {
        t->arrest_by = kNoObject;
    }
    raise(world_, "ArrestFailed", suspect, officer.id, static_cast<std::int32_t>(why));
    finish_action(officer, false);
}

void Simulation::arrest_interrupted(const Mover& officer) {
    for (const Action& a : officer.actions) {
        if (a.type == Action::Type::Arrest && a.mode == 0) {
            if (PersonState* t = persons_.find(a.other); t && t->arrest_by == officer.id) {
                t->arrest_by = kNoObject;
            }
            raise(world_, "ArrestFailed", a.other, officer.id, static_cast<std::int32_t>(ArrestFail::OfficerDown));
            return;
        }
    }
}

void Simulation::arrest_step(Mover& m, Action& a) {
    const ArrestRules& r = setup_.arrest;
    PersonState* me = persons_.find(m.id);
    PersonState* t = persons_.find(a.other);
    Mover* tm = world_.mover(a.other);
    const std::uint32_t ts = world_.slot(a.other);
    // A suspect on the run is chased: run after it, to where it is now, until it is lost.
    const bool running = t && tm && !tm->vehicle &&
                         (t->fleeing || (!tm->actions.empty() && tm->actions.front().type == Action::Type::Flee));
    if (running && ts != World::kNoSlot) {
        const Vec3 at = world_.position(ts);
        if (distance_xy(world_.position(m.slot), at) > r.lose_range) {
            arrest_failed(m, a.other, ArrestFail::Escaped);
            return;
        }
    }
    if (m.next < m.route.size()) { // still walking up
        if (!walk(m, running ? r.chase_run_factor : 1)) {
            // Refresh after moving. Skipping every tenth step would reduce
            // the effective chase speed below the runner's 2.2 multiplier.
            if (running && ts != World::kNoSlot && !m.route.empty() && (tick_ + m.id.value) % 10 == 0 &&
                distance_xy(m.route.back().position, world_.position(ts)) > r.reach) {
                a.started = false;
            }
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    if (!me || !t || !tm || ts == World::kNoSlot || me->leading || t->led_by || t->carried_by || tm->vehicle ||
        t->dead || (t->arrest_by && t->arrest_by != m.id) || me->injured) {
        arrest_failed(m, a.other, ArrestFail::Invalid);
        return;
    }
    const Vec3 pos = world_.position(m.slot), tp = world_.position(ts);

    // Holds the suspect from now on: it stands in front of the officer with its rotation.
    auto take_hold = [&] {
        me->leading = a.other;
        t->led_by = m.id;
        t->arrest_by = kNoObject;
        t->arrested = a.mode == 0;
        t->gave_up = 0;
        t->beaten_by = kNoObject;
        t->fleeing = false;
        m.linked = a.other;
        m.speed = 0;
        if (tm->sustained) {
            end_sustained(*tm, false);
        }
        tm->actions.clear();
        tm->route.clear();
        tm->next = 0;
        tm->speed = 0;
        tm->house = m.house;
        tm->house_entry = m.house_entry;
        const auto flags = world_.flags(ts);
        world_.set_flags(ts, m.house ? (flags | kInHouse) : (flags & ~kInHouse));
        Vec3 at = hold_point(m);
        at.z = held_z(*this, m, pos, at.x, at.y);
        world_.set_position(ts, at);
        world_.set_rotation(ts, world_.rotation(m.slot));
        tm->heading = m.heading;
    };

    switch (a.phase) {
    case 0: { // walked up
        if (a.timer > 0) { // it broke free by running: a moment before the officer follows
            a.timer -= dt_;
            if (a.timer <= 0) {
                a.started = false;
            }
            return;
        }
        if (distance_xy(pos, tp) > r.reach * 1.5f) {
            if (!running && ++a.tries > r.max_tries) {
                arrest_failed(m, a.other, ArrestFail::Escaped);
            } else {
                a.started = false; // it walked off or runs: follow
            }
            return;
        }
        if (running) {
            // Caught up with it: it stops running, and the arrest goes on as for one standing.
            if (!tm->actions.empty() && tm->actions.front().type == Action::Type::Flee) {
                tm->actions.erase(tm->actions.begin());
                tm->route.clear();
                tm->next = 0;
            }
            tm->speed = 0;
            t->fleeing = false;
            t->hunted = false;
        }
        if (a.mode == 1) { // a link (scripted scenes): at once, never resisted
            take_hold();
            finish_action(m, true);
            return;
        }
        ArrestOutcome outcome = roll_resistance(*t, a);
        // A suspect who would fight attacks of its own accord.
        if (outcome == ArrestOutcome::Fight && !hook_allows_attack(a.other, m.id, HookAttack::Fists)) {
            outcome = ArrestOutcome::Comply;
        }
        face(m, tp);
        if (outcome != ArrestOutcome::Comply) {
            ++a.rounds;
            raise(world_, "ArrestResisted", a.other, m.id, static_cast<std::int32_t>(outcome));
        }
        switch (outcome) {
        case ArrestOutcome::Roll:
        case ArrestOutcome::Comply: {
            raise(world_, "ArrestStarted", a.other, m.id);
            a.phase = 1;
            a.timer = std::max(0.0f, r.take_hold_time);
            t->arrest_by = m.id;
            t->fleeing = false;
            if (tm->sustained) {
                end_sustained(*tm, false);
            }
            tm->actions.clear();
            tm->route.clear();
            tm->next = 0;
            tm->speed = 0;
            // It turns its back to the officer, who takes it by the arms.
            tm->heading = m.heading;
            world_.set_rotation(ts, rotation_z(m.heading));
            world_.set_flags(ts, world_.flags(ts) | kUpright);
            break;
        }
        case ArrestOutcome::Shove: {
            a.phase = 2;
            a.timer = std::max(0.0f, r.shove_time);
            // It stands to shove, then carries on with what it was doing.
            const float h = heading_to(tp, pos);
            tm->heading = h;
            world_.set_rotation(ts, rotation_z(h));
            Action wait;
            wait.type = Action::Type::Wait;
            wait.value = r.shove_time;
            push_action(a.other, wait, ActionInsert::Insert);
            break;
        }
        case ArrestOutcome::Fight: {
            // The suspect fights to the end; the officer fights back until it gives up or goes
            // down, then takes hold of it (the arrest comes back to the front).
            const ObjectId officer = m.id, suspect = a.other;
            a.phase = 0;
            a.started = false;
            Action theirs;
            theirs.type = Action::Type::FistFight;
            theirs.other = officer;
            theirs.mode = 1;
            push_action(suspect, theirs, ActionInsert::NewList);
            Action mine;
            mine.type = Action::Type::FistFight;
            mine.other = suspect;
            mine.mode = 2;
            push_action(officer, mine, ActionInsert::Insert); // `a` is not used after this
            return;
        }
        case ArrestOutcome::Flee: {
            Action run;
            run.type = Action::Type::Flee;
            run.target = pos;
            run.value = r.flee_range;
            push_action(a.other, run, ActionInsert::NewList);
            a.timer = std::max(0.0f, r.flee_head_start); // then after it
            return;
        }
        }
        return;
    }
    case 1: { // taking hold: the suspect is brought to where it will be held, evenly over the clip
        a.timer -= dt_;
        const float k = std::clamp(dt_ / std::max(a.timer + dt_, dt_), 0.0f, 1.0f);
        Vec3 goal = hold_point(m);
        goal.z = held_z(*this, m, pos, goal.x, goal.y);
        world_.set_position(ts, tp + (goal - tp) * k);
        if (a.timer > 0) {
            return;
        }
        if (!hook_allows_arrest(a.other, m.id)) {
            arrest_failed(m, a.other, ArrestFail::Refused);
            return;
        }
        take_hold();
        raise(world_, "Arrested", a.other, m.id);
        finish_action(m, true);
        return;
    }
    default: { // 2: shoved off, the officer staggers back
        a.timer -= dt_;
        Vec3 away = pos - tp;
        away.z = 0;
        const float len = length_xy(away);
        const Vec3 dir = len > 1e-3f ? away * (1 / len) : Vec3{-std::cos(m.heading), -std::sin(m.heading), 0};
        Vec3 next = pos + dir * (r.shove_distance * dt_ / std::max(r.shove_time, 1e-3f));
        if (m.house || grid_.empty() || grid_.passable(m.params.mover_class, next.x, next.y)) {
            next.z = m.house ? pos.z : ground_height_near({next.x, next.y, pos.z});
            world_.set_position(m.slot, next);
        }
        if (a.timer > 0) {
            return;
        }
        arrest_failed(m, a.other, ArrestFail::Shoved);
        return;
    }
    }
}

// --- Fists -------------------------------------------------------------------------

void Simulation::fist_step(Mover& m, Action& a) {
    const CombatRules& r = setup_.combat;
    const ArrestRules& ar = setup_.arrest;
    if (m.next < m.route.size()) { // walking up, or after it
        if (a.agent != 0) {
            a.value += dt_;
            if (a.value > ar.chase_time) {
                finish_action(m, false); // it got away
                return;
            }
        }
        if (!walk(m, 1)) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    const std::uint32_t ts = world_.slot(a.other);
    const PersonState* t = persons_.find(a.other);
    const Mover* tm = world_.mover(a.other);
    if (ts == World::kNoSlot || !t || !tm || tm->vehicle || t->carried_by || t->led_by ||
        (world_.flags(ts) & kHidden)) {
        finish_action(m, false);
        return;
    }
    if (t->injured) {
        finish_action(m, true); // down: won
        return;
    }
    if (t->gave_up > 0 && a.mode != 1) {
        finish_action(m, true); // it gave up (a fight to the end goes on)
        return;
    }
    const Vec3 pos = world_.position(m.slot), tp = world_.position(ts);
    if (distance_xy(pos, tp) > r.fist_reach * 1.5f) {
        a.phase = 1;
        if (a.agent == 0 && ++a.tries > 6) {
            finish_action(m, false); // never got to it
        } else {
            a.started = false; // follow it
        }
        return;
    }
    a.phase = 2;
    a.agent = 1;
    a.value = 0;
    face(m, tp);
    if (a.timer > 0) {
        a.timer -= dt_;
        return;
    }
    persons_.damage_source() = {true, m.id, static_cast<std::uint8_t>(DamageCause::Fists), 0, false, tp};
    persons_.hurt(a.other, InjuryReason::Unknown, r.fist_power, person_events_);
    persons_.damage_source() = {};
    events_.push_back(event::FistHit{m.id, a.other});
    a.timer = r.fist_interval;
    const bool to_the_end = a.mode == 1;
    const bool last = a.mode == 0 && --a.rounds <= 0;
    fist_landed(m, a.other, to_the_end); // may change the victim's queue, never this one
    if (last) {
        finish_action(m, true);
    }
}

void Simulation::fist_landed(Mover& attacker, ObjectId victim, bool /*to_the_end*/) {
    const ArrestRules& r = setup_.arrest;
    PersonState* v = persons_.find(victim);
    Mover* vm = world_.mover(victim);
    if (!v || !vm || v->injured || v->dead || v->led_by || v->arrest_by || vm->vehicle) {
        return;
    }
    // Beaten: someone not of the squad gives up (hands up).
    if (v->role != PersonRole::Squad && v->health < v->max_health * r.give_up_share) {
        if (v->gave_up <= 0) {
            give_up(victim, attacker.id, r.give_up_time);
        }
        return;
    }
    if (v->gave_up > 0) {
        return;
    }
    if (!vm->actions.empty() && vm->actions.front().type == Action::Type::FistFight) {
        return; // fighting already
    }
    // A player's unit that is busy carries on; anyone else turns to the attacker.
    const bool idle = vm->actions.empty();
    if (!idle && world_.owner(vm->slot) != kNoPlayer) {
        return;
    }
    const Vec3 at = world_.position(attacker.slot);
    if (r.fight_back && (v->role == PersonRole::Gangster || v->role == PersonRole::Squad) &&
        hook_allows_attack(victim, attacker.id, HookAttack::Fists)) {
        Action back;
        back.type = Action::Type::FistFight;
        back.other = attacker.id;
        back.mode = 2; // until the attacker gives up or goes down
        // It reels first and answers half a round later: the blows alternate.
        back.phase = 1;
        back.rounds = setup_.combat.fist_rounds;
        back.timer = setup_.combat.fist_interval * 0.5f;
        push_action(victim, back, ActionInsert::NewList);
        face(*vm, at);
        return;
    }
    // It cowers where it is while it is beaten, then goes on (its path, its errand).
    face(*vm, at);
    if (idle || vm->actions.front().type != Action::Type::Wait) {
        Action cower;
        cower.type = Action::Type::Wait;
        cower.value = setup_.combat.fist_interval * 1.5f;
        push_action(victim, cower, ActionInsert::Insert);
    }
}

void Simulation::give_up(ObjectId person, ObjectId winner, float seconds) {
    PersonState* p = persons_.find(person);
    if (!p || p->injured) {
        return;
    }
    p->gave_up = seconds;
    p->beaten_by = winner;
    p->fleeing = false;
    if (Mover* m = world_.mover(person)) {
        if (m->sustained) {
            end_sustained(*m, false);
        }
        m->actions.clear();
        m->route.clear();
        m->next = 0;
        m->speed = 0;
        if (const std::uint32_t ws = world_.slot(winner); ws != World::kNoSlot && !m->vehicle) {
            face(*m, world_.position(ws));
        }
    }
    raise(world_, "GaveUp", person, winner);
}

// --- Every tick --------------------------------------------------------------------

void Simulation::update_struggles() {
    for (PersonState& p : persons_.all_mutable()) {
        if (p.gave_up > 0) {
            p.gave_up = std::max(0.0f, p.gave_up - dt_);
            if (p.gave_up <= 0) {
                p.beaten_by = kNoObject;
            }
        }
        // Taken hold of: only while its officer is still at it (an officer that went down or
        // was given another order lets go of it).
        if (p.arrest_by) {
            const Mover* om = world_.mover(p.arrest_by);
            const bool holding = om && !om->actions.empty() && om->actions.front().type == Action::Type::Arrest &&
                                 om->actions.front().other == p.id && om->actions.front().phase == 1;
            if (!holding) {
                p.arrest_by = kNoObject;
            }
        }
        if (!p.led_by) {
            continue;
        }
        // Release the companion when the leader can no longer escort it or the dog is hurt.
        Mover* om = world_.mover(p.led_by);
        const PersonState* op = persons_.find(p.led_by);
        if (!om || !op || op->injured || (om->vehicle && !in_basket(*om)) ||
            (p.rescue_dog && (p.injured || p.dead))) {
            if (om) {
                release_led(*om, false);
            } else {
                p.led_by = kNoObject;
            }
            continue;
        }
        const std::uint32_t ps = world_.slot(p.id);
        Mover* pm = world_.mover(p.id);
        if (ps == World::kNoSlot || !pm) {
            continue;
        }
        Vec3 at = hold_point(*om);
        at.z = held_z(*this, *om, world_.position(om->slot), at.x, at.y);
        world_.set_position(ps, at);
        world_.set_rotation(ps, world_.rotation(om->slot));
        pm->heading = om->heading;
        pm->running = false;
        pm->speed = om->speed; // walks as fast as it is led (views animate the legs)
        if (pm->house != om->house) { // through a door with its officer
            pm->house = om->house;
            pm->house_entry = om->house_entry;
            const std::uint32_t f = world_.flags(ps);
            world_.set_flags(ps, om->house ? (f | kInHouse) : (f & ~kInHouse));
        }
    }
}

void Simulation::write_struggles(Snapshot& out) const {
    for (ObjectState& s : out.objects) {
        ObjectId partner;
        s.struggle = static_cast<std::uint8_t>(struggle_of(s.id, &partner));
        s.partner = partner;
    }
    // The other side of a strike or a shove.
    for (std::size_t i = 0; i < out.objects.size(); ++i) {
        const auto st = static_cast<Struggle>(out.objects[i].struggle);
        if (st != Struggle::FistStrike && st != Struggle::Shoved) {
            continue;
        }
        const ObjectId self = out.objects[i].id;
        ObjectState* v = state_of(out, out.objects[i].partner);
        if (!v) {
            continue;
        }
        const auto vs = static_cast<Struggle>(v->struggle);
        if (st == Struggle::FistStrike && (vs == Struggle::None || vs == Struggle::FistGuard)) {
            v->struggle = static_cast<std::uint8_t>(Struggle::FistHit);
            v->partner = self;
        } else if (st == Struggle::Shoved && vs == Struggle::None) {
            v->struggle = static_cast<std::uint8_t>(Struggle::Shoving);
            v->partner = self;
        }
    }
}

} // namespace oe::sim
