#include "oe/sim/persons.hpp"

#include "oe/sim/fire.hpp"
#include "oe/sim/person_presence.hpp"
#include "oe/sim/world.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

std::string_view injury_reason_name(InjuryReason r) {
    switch (r) {
    case InjuryReason::Unknown: return "unknown";
    case InjuryReason::Fire: return "fire";
    case InjuryReason::Shot: return "shot";
    case InjuryReason::Energy: return "energy";
    case InjuryReason::Drown: return "drown";
    case InjuryReason::ContamAtomic: return "atomic contamination";
    case InjuryReason::ContamChemical: return "chemical contamination";
    case InjuryReason::ContamBiological: return "biological contamination";
    }
    return "unknown";
}

namespace {

float finite_or(float v, float fallback) {
    return std::isfinite(v) ? v : fallback;
}

InjuryReason reason_of(std::int32_t v) {
    return v >= 0 && v < kInjuryReasonCount ? static_cast<InjuryReason>(v) : InjuryReason::Unknown;
}

} // namespace

void PersonSystem::change_prototype(ObjectId id, const model::PersonPrototype& prototype) {
    PersonState* p = find(id);
    if (!p) {
        return;
    }
    if (prototype.role >= 0 && prototype.role < kPersonRoleCount) {
        p->role = static_cast<PersonRole>(prototype.role);
    }
    p->resistance = prototype.resistance;
    p->paramedic_team = prototype.paramedic_team;
    p->rescue_dog = prototype.rescue_dog;
    p->squad_type = prototype.squad_type;
    if (p->role == PersonRole::Squad) {
        p->behaviour = std::max(0, p->squad_type);
    } else if (p->role == PersonRole::Animal) {
        p->behaviour = prototype.animal_role;
    }
    p->vest = 0;
    p->vest_from_resistance = false;
    take_vest(*p, prototype);
}

void PersonSystem::take_vest(PersonState& p, const model::PersonPrototype& prototype) const {
    constexpr std::int32_t kSquadPolice = 2;
    const float shot = p.resistance[static_cast<std::size_t>(InjuryReason::Shot)];
    if (prototype.vest > 0) {
        p.vest = std::clamp(prototype.vest, 0.0f, 1.0f);
    } else if (p.role == PersonRole::Squad && prototype.squad_type == kSquadPolice && rules_.vest_resistance > 0 &&
               shot >= rules_.vest_resistance) {
        p.vest = std::clamp(rules_.vest_protection, 0.0f, 1.0f);
        p.vest_from_resistance = true;
    }
}

void PersonSystem::add(ObjectId id, const model::PersonPrototype* prototype, const model::PersonTraits* traits,
                       bool squad) {
    const auto it = std::lower_bound(persons_.begin(), persons_.end(), id,
                                     [](const PersonState& p, ObjectId v) { return p.id < v; });
    if (it != persons_.end() && it->id == id) {
        return;
    }
    PersonState p;
    p.id = id;
    p.role = squad ? PersonRole::Squad : PersonRole::Civilian;
    if (prototype) {
        if (prototype->role >= 0 && prototype->role < kPersonRoleCount) {
            p.role = static_cast<PersonRole>(prototype->role);
        }
        p.resistance = prototype->resistance;
        p.paramedic_team = prototype->paramedic_team;
        p.rescue_dog = prototype->rescue_dog;
        p.squad_type = prototype->squad_type;
    }
    if (p.role == PersonRole::Squad) {
        p.behaviour = std::max(0, p.squad_type);
    } else if (p.role == PersonRole::Animal && prototype) {
        p.behaviour = prototype->animal_role;
    }
    if (traits) {
        if (traits->role > 0 && traits->role < kPersonRoleCount) {
            const auto placed = static_cast<PersonRole>(traits->role);
            // Civilian placements also occur on squad and animal prototypes. Only
            // a gangster template needs demoting to keep a bystander out of police calls.
            if (placed != PersonRole::Civilian || p.role == PersonRole::Gangster ||
                p.role == PersonRole::Civilian) {
                p.role = placed;
                if (traits->behaviour >= 0) p.behaviour = traits->behaviour;
            }
        }
        p.health = std::max(0.0f, traits->health);
        p.max_health = std::max(1000.0f, p.health);
        p.life = std::max(0.0f, traits->life);
        p.max_life = std::max(1000.0f, p.life);
        p.injured_drain = std::max(0.0f, traits->injured_life_drain);
        p.contamination_drain = std::max(0.0f, traits->contamination_life_drain);
        p.medical_gain = std::max(0.0f, traits->medical_life_gain);
        p.blood_puddle = traits->blood_puddle;
        p.reason = reason_of(traits->injury_reason);
        // A map person's own resistances replace the prototype's where set.
        for (std::size_t i = 0; i < p.resistance.size(); ++i) {
            if (traits->resistance[i] != 0) {
                p.resistance[i] = traits->resistance[i];
            }
        }
        if (traits->injured) {
            p.injured = true;
            p.health = 0;
            p.dead = p.life <= 0;
        }
    }
    if (prototype) {
        take_vest(p, *prototype);
    }
    persons_.insert(it, p);
}

PersonState* PersonSystem::find(ObjectId id) {
    const auto it = std::lower_bound(persons_.begin(), persons_.end(), id,
                                     [](const PersonState& p, ObjectId v) { return p.id < v; });
    return it != persons_.end() && it->id == id ? &*it : nullptr;
}

const PersonState* PersonSystem::find(ObjectId id) const {
    return const_cast<PersonSystem*>(this)->find(id);
}

void PersonSystem::set_dead(PersonState& p, InjuryReason reason, std::vector<PersonEvent>& events) {
    if (p.dead) {
        return;
    }
    p.dying = 0;
    if (!p.injured) {
        p.injured = true;
        p.reason = reason;
        p.health = 0;
        events.push_back(event::PersonInjured{p.id, reason});
    }
    p.dead = true;
    p.life = p.animal_casualty() ? -rules_.revival_reserve : 0;
    p.stable = false;
    p.bleeding = 0;
    events.push_back(event::PersonDied{p.id, p.reason});
}

static float damage_after_resistance(const PersonState& p, InjuryReason reason, float amount) {
    const auto index = static_cast<std::size_t>(reason);
    if (index >= p.resistance.size() || (reason == InjuryReason::Shot && p.vest_from_resistance)) {
        return amount;
    }
    return std::max(0.0f, amount - std::max(0.0f, p.resistance[index]));
}

void PersonSystem::note_damage(ObjectId id, InjuryReason reason, float lost, const DamageSource& source,
                               std::vector<PersonEvent>& events) const {
    if (!report_ || (!(lost > 0) && !source.hit)) {
        return;
    }
    const std::uint8_t cause = source.cause != 0 ? source.cause : static_cast<std::uint8_t>(reason);
    events.push_back(event::DamageDone{id, source.attacker, std::max(lost, 0.0f), cause, source.zone,
                                       source.continuous, source.point});
}

void PersonSystem::hurt(ObjectId id, InjuryReason reason, float amount, std::vector<PersonEvent>& events) {
    take_health(id, reason, amount, true, events);
}

void PersonSystem::take_health(ObjectId id, InjuryReason reason, float amount, bool ask,
                               std::vector<PersonEvent>& events) {
    PersonState* p = find(id);
    if (!p || !std::isfinite(amount) || amount <= 0) {
        return;
    }
    if (p->dead || p->injured) { // the injured lose life by draining only
        note_damage(id, reason, 0, source_, events);
        return;
    }
    amount = damage_after_resistance(*p, reason, amount);
    if (!(amount > 0)) {
        note_damage(id, reason, 0, source_, events);
        return;
    }
    if (ask && damage_gate_) {
        const std::uint8_t cause = source_.cause != 0 ? source_.cause : static_cast<std::uint8_t>(reason);
        amount = damage_gate_(id, source_.attacker, cause, amount, source_.continuous, source_.seconds,
                              source_.point);
        if (!(amount > 0)) {
            note_damage(id, reason, 0, source_, events);
            return;
        }
    }
    p->reason = reason;
    const float before = p->health;
    p->health = std::max(0.0f, p->health - amount);
    note_damage(id, reason, before - p->health, source_, events);
    if (p->health <= 0) {
        collapse(*p, reason, events);
    }
}

bool PersonSystem::may_collapse(PersonState& p, InjuryReason reason) {
    if (!collapse_gate_ || collapse_gate_(p.id, static_cast<std::uint8_t>(reason))) {
        return true;
    }
    p.health = std::max(1.0f, p.max_health * 0.02f);
    return false;
}

void PersonSystem::collapse(PersonState& p, InjuryReason reason, std::vector<PersonEvent>& events) {
    if (!p.injured && may_collapse(p, reason)) {
        bring_down(p, reason, events);
    }
}

void PersonSystem::wound(ObjectId id, float amount, float bleed, std::vector<PersonEvent>& events) {
    PersonState* p = find(id);
    if (!p || p->dead) {
        return;
    }
    float damage = damage_after_resistance(*p, InjuryReason::Shot, amount);
    bool ask = true;
    if (damage_gate_ && !p->injured && damage > 0 && std::isfinite(amount)) {
        // Asked here, so the bleeding goes with what the hook leaves of the wound.
        const std::uint8_t cause = source_.cause != 0 ? source_.cause
                                                       : static_cast<std::uint8_t>(InjuryReason::Shot);
        const float left = damage_gate_(id, source_.attacker, cause, damage, false, 0, source_.point);
        const float share = std::max(left, 0.0f) / damage;
        amount *= share;
        damage *= share;
        ask = false;
    }
    if (std::isfinite(bleed) && bleed > 0 && damage > 0 && std::isfinite(amount)) {
        const float added = bleed * (damage / amount);
        p->bleeding = std::min(std::max(rules_.max_bleeding, 0.0f), p->bleeding + added);
        p->stable = false; // a fresh wound: it drains again
        p->tended = false;
    }
    if (!ask && !(amount > 0)) {
        note_damage(id, InjuryReason::Shot, 0, source_, events);
        return;
    }
    take_health(id, InjuryReason::Shot, amount, ask, events);
}

void PersonSystem::injure(ObjectId id, InjuryReason reason, std::vector<PersonEvent>& events) {
    PersonState* p = find(id);
    if (!p || p->injured || !may_collapse(*p, reason)) {
        return;
    }
    if (source_.hit) { // what a collapse takes is the rest of the health
        note_damage(id, reason, p->health, source_, events);
    }
    bring_down(*p, reason, events);
}

void PersonSystem::bring_down(PersonState& state, InjuryReason reason, std::vector<PersonEvent>& events) {
    PersonState* p = &state;
    if (p->injured) {
        return;
    }
    p->injured = true;
    p->reason = reason;
    p->health = 0;
    p->stable = false;
    p->tended = false;
    if (reason == InjuryReason::Shot) {
        p->blood_puddle = true; // shot down: it lies in its blood
    }
    if (p->role == PersonRole::Animal) {
        p->injured_drain = p->max_life;
    } else if (!p->rescue_dog && p->life <= 0) {
        p->life = p->max_life;
    }
    events.push_back(event::PersonInjured{p->id, reason});
}

void PersonSystem::kill(ObjectId id, InjuryReason reason, std::vector<PersonEvent>& events) {
    if (PersonState* p = find(id)) {
        set_dead(*p, reason, events);
    }
}

void PersonSystem::heal(ObjectId id, float amount, std::vector<PersonEvent>& events) {
    PersonState* p = find(id);
    if (!p || p->dead || !std::isfinite(amount) || amount <= 0) return;
    float& value = p->injured ? p->life : p->health;
    const float limit = p->injured ? p->max_life : p->max_health;
    if (value >= limit) return;
    value = std::min(limit, value + amount);
    if (p->injured) {
        if (value > p->injured_drain) p->in_coma = false;
        p->dying = value <= 0 ? rules_.revival_reserve + value : 0;
        p->stable = value >= limit;
        p->tended |= p->stable;
    }
    if (value >= limit) events.push_back(event::PersonTreated{id, {}});
}

void PersonSystem::set_value(ObjectId id, PersonValue what, float value) {
    PersonState* p = find(id);
    if (!p || !std::isfinite(value)) {
        return;
    }
    switch (what) {
    case PersonValue::Health:
        p->health = value;
        break;
    case PersonValue::MaxHealth:
        p->max_health = value;
        break;
    case PersonValue::Life:
        if (p->dead) break;
        p->life = value;
        p->dying = p->injured && p->life == 0 ? rules_.revival_reserve : 0;
        if (p->life < p->max_life) p->stable = false;
        break;
    case PersonValue::Revive:
        if (p->dead) {
            break;
        }
        p->injured = false;
        p->in_coma = false;
        p->stable = false;
        p->tended = false;
        p->dying = 0;
        p->bleeding = 0;
        p->life = p->max_life;
        if (p->health <= 0) {
            p->health = p->max_health;
        }
        break;
    case PersonValue::MaxLife:
        p->max_life = value;
        break;
    case PersonValue::InjuredLifeDrain: p->injured_drain = std::max(0.0f, value); break;
    case PersonValue::ContaminationLifeDrain: p->contamination_drain = std::max(0.0f, value); break;
    case PersonValue::MedicalLifeGain: p->medical_gain = std::max(0.0f, value); break;
    case PersonValue::Role:
        if (value >= 0 && value < kPersonRoleCount) {
            p->role = static_cast<PersonRole>(static_cast<int>(value));
        }
        break;
    case PersonValue::Classified: p->classified = value != 0; break;
    case PersonValue::BloodPuddle: p->blood_puddle = value != 0; break;
    case PersonValue::UpgradeLevel: p->upgrade_level = static_cast<int>(std::clamp(value, 0.0f, 1000.0f)); break;
    case PersonValue::AutoHealDistance:
        p->auto_heal_distance = std::max(0.0f, value);
        p->idle_ticks = 0;
        break;
    case PersonValue::GangsterSymbolDisabled: p->gangster_symbol_disabled = value != 0; break;
    case PersonValue::Bleeding:
        p->bleeding = p->dead ? 0.0f : std::clamp(value, 0.0f, std::max(rules_.max_bleeding, 0.0f));
        break;
    case PersonValue::Vest:
        p->vest = std::clamp(value, 0.0f, 1.0f);
        p->vest_from_resistance = false; // a script's vest comes on top of any resistance
        break;
    case PersonValue::LongGun:
        p->long_gun = value >= 1.5f ? LongGun::Carbine : value >= 0.5f ? LongGun::Smg : LongGun::Rifle;
        break;
    }
}

void PersonSystem::set_resistance(ObjectId id, InjuryReason reason, float value) {
    PersonState* p = find(id);
    const auto r = static_cast<std::size_t>(reason);
    if (p && std::isfinite(value) && r < p->resistance.size()) {
        p->resistance[r] = value;
        if (reason == InjuryReason::Shot) {
            p->vest_from_resistance = false; // a script's resistance counts as it is
        }
    }
}

void PersonSystem::contaminate(ObjectId id, std::uint8_t bits, bool on) {
    if (PersonState* p = find(id)) {
        p->contamination = static_cast<std::uint8_t>(on ? (p->contamination | bits) : (p->contamination & ~bits));
    }
}

void PersonSystem::treat(PersonState& p, ObjectId by, bool keep_alive, std::uint64_t tick) {
    // Two simultaneous orders must not keep restarting one another's treatment delay.
    if (p.treated_tick == tick + 1) return;
    p.bleeding = 0; // the wound is dressed
    if (!p.treated_tick || p.treated_tick < tick || p.healer != by || p.keep_alive != keep_alive) {
        p.treatment_start = tick;
    }
    p.healer = by;
    p.treated_tick = tick + 1;
    p.keep_alive = keep_alive;
    if (p.injured) {
        p.classified = true;
    }
}

void PersonSystem::update(const World& world, const FireSystem& fire, std::uint64_t tick, float base_dt,
                          std::vector<PersonEvent>& events) {
    std::erase_if(persons_, [&](const PersonState& p) { return !world.exists(p.id); });
    for (PersonState& p : persons_) {
        if (p.carrying && !find(p.carrying)) {
            p.carrying = kNoObject;
        }
        if (p.carried_by && !find(p.carried_by)) {
            p.carried_by = kNoObject;
        }
        if (p.leading && !find(p.leading)) {
            p.leading = kNoObject;
        }
        if (p.led_by && !find(p.led_by)) {
            p.led_by = kNoObject;
        }
        if (p.dead) {
            continue;
        }
        if (waiting_for_scene(world, p.id)) continue;
        // A person of a lower LOD tier is stepped every `lod_period` ticks with a longer step
        // (docs/sim.md "Simulation LOD"); one being treated stays exact.
        float dt = base_dt;
        if (p.lod_period > 1) {
            if (p.treated_tick + 2 <= tick + 1 && (tick + p.id.value) % p.lod_period != 0) {
                continue;
            }
            if (p.treated_tick + 2 <= tick + 1) {
                dt = base_dt * static_cast<float>(p.lod_period);
            }
        }
        // Fire: the share of fire "life" lost since the last tick is lost health. A
        // collapse in the fire system arrives as its Injured event (Simulation).
        if (const float max = fire.max_life(p.id); max > 0) {
            const float condition = std::clamp(finite_or(fire.life(p.id) / max, 1.0f), 0.0f, 1.0f);
            if (condition < p.fire_condition && !p.injured) {
                const float before = p.health;
                p.health = std::max(0.0f, p.health - (p.fire_condition - condition) * p.max_health);
                if (report_) {
                    note_damage(p.id, InjuryReason::Fire, before - p.health, fire.harm(p.id), events);
                }
                if (p.health <= 0) {
                    collapse(p, InjuryReason::Fire, events);
                }
            }
            p.fire_condition = condition;
        }
        const bool treated = p.treated_tick == tick + 1;
        if (!treated) {
            p.keep_alive = false;
        } else {
            p.bleeding = 0;
        }
        // Bleeding takes health; at 0 the person goes down, shot.
        if (!p.injured && p.bleeding > 0) {
            float lost = p.bleeding * dt;
            if (damage_gate_) {
                const auto cause = static_cast<std::uint8_t>(InjuryReason::Shot);
                lost = damage_gate_(p.id, kNoObject, cause, lost, true, dt, {});
            }
            p.health = std::max(0.0f, p.health - lost);
            if (p.health <= 0) {
                collapse(p, InjuryReason::Shot, events);
            }
        }
        if (p.injured) {
            const double treated_for = static_cast<double>(tick - p.treatment_start) * base_dt;
            const bool helping = treated && !p.keep_alive && treated_for >= rules_.treatment_delay;
            float rate = helping ? p.medical_gain : 0;
            if (helping) p.tended = true;
            // Once helped, a patient left alone (or waiting out a new treatment's delay) holds.
            const bool holding = p.tended && !helping && !p.in_coma;
            if (!p.stable && !p.keep_alive && !holding) {
                rate -= p.in_coma ? rules_.coma_drain : p.injured_drain;
            }
            if (!p.in_coma) rate -= p.bleeding * std::max(rules_.bleed_life_factor, 0.0f);
            if (damage_gate_) { // the hook sees what is drained; healing is left alone
                const float drain = (helping ? p.medical_gain : 0) - rate;
                if (drain > 0) {
                    const float asked = drain * dt;
                    const auto cause = static_cast<std::uint8_t>(p.reason);
                    const float left = damage_gate_(p.id, kNoObject, cause, asked, true, dt, {});
                    if (left != asked) rate += (asked - left) / dt;
                }
            }
            // Round the dose before adding it. A fused 5 - 100 * 0.05f leaves a tiny
            // negative life and can kill a carried patient early on some targets.
            const float delta = rate * dt;
            p.life = std::min(p.max_life, p.life + delta);
            // Animals and rescue dogs enter coma with the reserve exhausted. The next
            // update reports death, even when the last injury step overshot zero.
            if (!p.in_coma && p.life <= 0 && p.animal_casualty()) {
                p.life = -rules_.revival_reserve;
            } else if (p.life <= -rules_.revival_reserve || (p.carried_by && p.life < 0)) {
                set_dead(p, p.reason, events);
                continue;
            }
            if (p.life <= 0) p.in_coma = true;
            if (helping && p.life > p.injured_drain) p.in_coma = false;
            p.dying = p.life <= 0 ? rules_.revival_reserve + p.life : 0;
            if (helping && !p.stable && p.life >= p.max_life) {
                p.stable = true;
                events.push_back(event::PersonTreated{p.id, p.healer});
            }
        } else {
            if (treated && !p.keep_alive && p.health < p.max_health) {
                p.health = std::min(p.max_health, p.health + p.medical_gain * dt);
                if (p.health >= p.max_health) {
                    events.push_back(event::PersonTreated{p.id, p.healer});
                }
            }
        }
    }
}

} // namespace oe::sim
