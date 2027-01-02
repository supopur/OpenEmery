// Move keeps the action (docs/sim.md "Move keeps the action"; SimSetup::move_keeps_action).
//
// A player's Move does not cancel a running Shoot, Extinguish or Cool of a person: the action
// leaves the queue for Mover::sustained and goes on beside the walk, at its target, until the
// target is down, put out or gone, out of reach or sight, or the player gives another order. When
// the walk is over the action comes back to the front of the queue and carries on standing. Only
// the moves of a player's order carry cmd::MoveTo::keep_action (the script bridge sets it while
// a player's command runs); a script's own moves end a kept action, as every new order did in the
// original.
#include "oe/sim/simulation.hpp"
#include "oe/sim/hand_reach.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>

namespace oe::sim {
namespace {

constexpr float kOutOfSightSeconds = 1.0f; // a kept Shoot whose target stays hidden this long ends

} // namespace

bool Simulation::sustainable(Action::Type type) {
    return type == Action::Type::Shoot || type == Action::Type::Extinguish || type == Action::Type::Cool;
}

bool Simulation::walking_action(Action::Type type) {
    return type == Action::Type::Move || type == Action::Type::MoveWithHose || type == Action::Type::FollowPath;
}

void Simulation::prepare_move(Mover& m, bool keep, ActionInsert insert) {
    if (insert != ActionInsert::NewList && insert != ActionInsert::ReplaceFirst) {
        return; // an appended or inserted walk leaves the front alone
    }
    if (!keep || !setup_.move_keeps_action || m.vehicle_like() || m.vehicle || !persons_.find(m.id)) {
        if (m.sustained) {
            end_sustained(m, false); // a script's own move: a new list, as in the original
        }
        return;
    }
    if (m.actions.empty()) {
        return;
    }
    const Action& front = m.actions.front();
    if (walking_action(front.type)) {
        return; // walking already (with or without a kept action): only the way changes
    }
    const bool hand = front.type == Action::Type::Shoot ||
                      static_cast<ExtinguishMode>(front.mode) == ExtinguishMode::Hand;
    if (!front.started || !sustainable(front.type) || !hand) {
        if (m.sustained) {
            end_sustained(m, false);
        }
        return;
    }
    // The front goes on beside the walk: no AbortAction for it.
    if (m.sustained) {
        end_sustained(m, false);
    }
    m.sustained = front;
    m.sustained->started = true;
    m.actions.erase(m.actions.begin());
    m.route.clear();
    m.next = 0;
}

void Simulation::end_sustained(Mover& m, bool success) {
    if (!m.sustained) {
        return;
    }
    const Action done = *m.sustained;
    m.sustained.reset();
    queue_action_call(success ? MissionCall::Kind::PostAction : MissionCall::Kind::AbortAction, m, done);
    events_.push_back(event::ActionFinished{m.id, done.type, success, 0, done.other});
}

void Simulation::resume_sustained(Mover& m) {
    if (!m.sustained || !m.actions.empty()) {
        return;
    }
    const PersonState* me = persons_.find(m.id);
    if (!me || me->injured || me->carried_by || me->led_by || me->arrest_by || me->gave_up > 0 || m.vehicle) {
        end_sustained(m, false);
        return;
    }
    // Only if it can go on from where the walk ended (a hose that stopped the walk short of
    // reach ends it): it does not walk back into reach.
    const Action& a = *m.sustained;
    const Vec3 pos = world_.position(m.slot);
    bool in_reach = false;
    if (a.type == Action::Type::Shoot) {
        const std::uint32_t ts = world_.slot(a.other);
        in_reach = ts != World::kNoSlot && distance_xy(pos, world_.position(ts)) <= shot_stats(m.id).range;
    } else if (const auto* line = hose_of(m.id); line && line->size != HoseSize::None) {
        // The native nozzle checks range, pressure and exposure again at the end of the walk.
        in_reach = water_available(*line);
    } else if (a.type == Action::Type::Extinguish && a.fire) {
        const auto f = fire_.fire(a.fire);
        in_reach = f && distance_xy(pos, f->position) <= hand_reach(fire_.params(), line);
    } else {
        const std::uint32_t ts = world_.slot(a.other);
        in_reach = ts != World::kNoSlot && distance_xy(pos, world_.position(ts)) <= hand_reach(fire_.params(), line);
    }
    if (!in_reach) {
        end_sustained(m, false);
        return;
    }
    Action back = *m.sustained;
    m.sustained.reset();
    back.started = true; // nothing to plan: it is in reach
    m.actions.push_back(std::move(back));
    m.route.clear();
    m.next = 0;
}

void Simulation::sustained_step(Mover& m) {
    Action& a = *m.sustained;
    const PersonState* me = persons_.find(m.id);
    if (!me || me->injured || me->carried_by || me->led_by || me->arrest_by || me->gave_up > 0 || m.vehicle) {
        end_sustained(m, false);
        return;
    }
    const Vec3 pos = world_.position(m.slot);
    if (a.type == Action::Type::Shoot) {
        const std::uint32_t ts = world_.slot(a.other);
        if (ts == World::kNoSlot || (world_.flags(ts) & kHidden)) {
            end_sustained(m, false);
            return;
        }
        if (const PersonState* t = persons_.find(a.other); t && t->injured) {
            end_sustained(m, true); // it is down
            return;
        }
        const Vec3 tp = world_.position(ts);
        const ShotStats st = shot_stats(m.id);
        if (distance_xy(pos, tp) > st.range * 1.05f) {
            end_sustained(m, false); // walked out of range
            return;
        }
        CombatState& cs = world_.edit_combat(m.id);
        cs.aim_target = a.other;
        cs.aim_until = tick_ + 2;
        if (a.timer > 0) {
            a.timer -= dt_; // still taking aim
            return;
        }
        if (tick_ < cs.next_shot_tick) {
            return; // the rate of fire
        }
        if (!line_of_sight(world_, pos, tp)) {
            a.value += dt_;
            if (a.value > kOutOfSightSeconds) {
                end_sustained(m, false); // out of sight
            }
            return;
        }
        a.value = 0;
        // While walking it keeps firing at its rate until the target is down (the original's
        // Shoot standing still fires once; shoot_step).
        fire_shot(m.id, pos, a.other, tp, st);
        return;
    }
    if (!can_extinguish_at(m, pos, a.other, a.fire)) {
        end_sustained(m, false);
        return;
    }
    if (water_attack(m, a, true)) return;
    // Extinguish, Cool: a hand line (a hose or an extinguisher) aimed while walking.
    Vec3 goal;
    bool burning = false;
    if (a.type == Action::Type::Extinguish && a.fire) {
        const auto f = fire_.fire(a.fire);
        if (!f) {
            end_sustained(m, true); // that fire is gone
            return;
        }
        goal = f->position;
        burning = f->heat_release > 0.0f;
    } else {
        const std::uint32_t ts = world_.slot(a.other);
        if (ts == World::kNoSlot) {
            end_sustained(m, false);
            return;
        }
        goal = world_.position(ts);
        burning = fire_.is_burning(a.other);
    }
    if (distance_xy(pos, goal) > hand_reach(fire_.params(), hose_of(m.id)) * 1.05f) {
        end_sustained(m, false); // walked out of reach (or the hose held it back short of it)
        return;
    }
    const auto agent = static_cast<Agent>(std::min<std::uint8_t>(a.agent, kAgentCount - 1));
    const FireParams& fp = fire_.params();
    if (a.type == Action::Type::Extinguish) {
        const bool agent_cools = fp.agents_enabled < 0.5f || fp.agents[static_cast<std::size_t>(agent)].cools >= 0.5f;
        if (!fire_.needs_extinguish(a.fire ? kNoObject : a.other, a.fire, agent_cools)) {
            end_sustained(m, true); // put out
            return;
        }
    } else if (const float limit = setup_.hoses.cool_seconds;
               limit > 0 && static_cast<float>(a.path) * dt_ >= limit) {
        end_sustained(m, true); // cooled long enough
        return;
    }
    if (!draw_water(m)) {
        end_sustained(m, false); // the hose came off, the extinguisher is empty
        return;
    }
    if (!nozzle_ready(m)) return; // the water is still on its way through the hose
    const float rate = (a.value > 0.0f ? a.value : 20.0f * fp.legacy_flow_per_energy) * nozzle_share(m);
    add_jet(m, ExtinguishMode::Hand, agent, rate, goal, burning);
    if (a.type == Action::Type::Extinguish) {
        fire_.extinguish(a.fire ? kNoObject : a.other, a.fire, agent, rate * dt_, &pos, m.id, fire_events_);
    } else {
        fire_.cool(a.other, kNoFire, agent, rate * dt_, &pos, m.id, fire_events_);
        ++a.path;
    }
}

} // namespace oe::sim
