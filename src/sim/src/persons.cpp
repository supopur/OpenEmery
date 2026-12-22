#include "oe/sim/persons.hpp"

#include "oe/sim/fire.hpp"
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
    }
    if (traits) {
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

// Life ran out: an injured person has rules_.revive_seconds left for a doctor; one not lying
// injured (a script setting life 0 on a standing person) and a zero countdown die at once.
void PersonSystem::start_dying(PersonState& p, std::vector<PersonEvent>& events) {
    if (p.dead || p.dying > 0) {
        return;
    }
    p.life = 0;
    p.stable = false;
    if (!p.injured || rules_.revive_seconds <= 0) {
        set_dead(p, p.reason, events);
        return;
    }
    p.dying = rules_.revive_seconds;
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
    p.life = 0;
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

void PersonSystem::hurt(ObjectId id, InjuryReason reason, float amount, std::vector<PersonEvent>& events) {
    PersonState* p = find(id);
    if (!p || !std::isfinite(amount) || amount <= 0 || p->dead) {
        return;
    }
    if (p->injured) {
        return; // the injured lose life by draining only
    }
    amount = damage_after_resistance(*p, reason, amount);
    if (!(amount > 0)) return;
    p->reason = reason;
    p->health = std::max(0.0f, p->health - amount);
    if (p->health <= 0) {
        injure(id, reason, events);
    }
}

void PersonSystem::wound(ObjectId id, float amount, float bleed, std::vector<PersonEvent>& events) {
    PersonState* p = find(id);
    if (!p || p->dead) {
        return;
    }
    const float damage = damage_after_resistance(*p, InjuryReason::Shot, amount);
    if (std::isfinite(bleed) && bleed > 0 && damage > 0 && std::isfinite(amount)) {
        const float added = bleed * (damage / amount);
        p->bleeding = std::min(std::max(rules_.max_bleeding, 0.0f), p->bleeding + added);
        p->stable = false; // a fresh wound: it drains again
    }
    hurt(id, InjuryReason::Shot, amount, events);
}

void PersonSystem::injure(ObjectId id, InjuryReason reason, std::vector<PersonEvent>& events) {
    PersonState* p = find(id);
    if (!p || p->injured) {
        return;
    }
    p->injured = true;
    p->reason = reason;
    p->health = 0;
    p->stable = false;
    if (reason == InjuryReason::Shot) {
        p->blood_puddle = true; // shot down: it lies in its blood
    }
    if (p->life <= 0) {
        p->life = p->max_life; // a fresh injury starts with full life to lose
    }
    events.push_back(event::PersonInjured{id, reason});
}

void PersonSystem::kill(ObjectId id, InjuryReason reason, std::vector<PersonEvent>& events) {
    if (PersonState* p = find(id)) {
        set_dead(*p, reason, events);
    }
}

void PersonSystem::set_value(ObjectId id, PersonValue what, float value, std::vector<PersonEvent>& events) {
    PersonState* p = find(id);
    if (!p || !std::isfinite(value)) {
        return;
    }
    switch (what) {
    case PersonValue::Health:
        p->health = std::clamp(value, 0.0f, p->max_health);
        if (p->health <= 0 && !p->injured) {
            injure(id, p->reason, events);
        }
        break;
    case PersonValue::MaxHealth:
        p->max_health = std::max(1.0f, value);
        p->health = std::min(p->health, p->max_health);
        break;
    case PersonValue::Life:
        if (p->dead) {
            break; // the dead stay dead
        }
        p->life = std::clamp(value, 0.0f, p->max_life);
        if (p->life <= 0) {
            start_dying(*p, events);
        } else {
            p->dying = 0;
        }
        break;
    case PersonValue::Revive:
        if (p->dead) {
            break;
        }
        p->injured = false;
        p->stable = false;
        p->dying = 0;
        p->bleeding = 0;
        p->life = p->max_life;
        if (p->health <= 0) {
            p->health = p->max_health;
        }
        break;
    case PersonValue::MaxLife:
        p->max_life = std::max(1.0f, value);
        p->life = std::min(p->life, p->max_life);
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
    case PersonValue::AutoHealDistance: p->auto_heal_distance = std::max(0.0f, value); break;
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
    p.bleeding = 0; // the wound is dressed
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
        // Hidden by a script or free play (an accident scene not happened yet; not one inside a
        // vehicle or a house): it waits as it is, losing no life (likely: BFERF hides its scenes
        // with injured people until their event starts; docs/sim.md "Casualties").
        if (const std::uint32_t slot = world.slot(p.id); slot != World::kNoSlot) {
            const std::uint32_t f = world.flags(slot);
            if ((f & kHidden) && !(f & (kInVehicle | kInHouse))) {
                continue;
            }
        }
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
                p.health = std::max(0.0f, p.health - (p.fire_condition - condition) * p.max_health);
                if (p.health <= 0) {
                    injure(p.id, InjuryReason::Fire, events);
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
            p.health = std::max(0.0f, p.health - p.bleeding * dt);
            if (p.health <= 0) {
                injure(p.id, InjuryReason::Shot, events);
            }
        }
        if (p.injured) {
            if (p.dying > 0) {
                // Life ran out: a treatment now revives (also one that would only hold life),
                // otherwise the countdown runs down to death.
                if (treated) {
                    p.life = std::min(p.max_life, p.life + p.medical_gain * dt);
                    p.dying = 0;
                } else {
                    p.dying -= dt;
                    if (p.dying <= 0) {
                        set_dead(p, p.reason, events);
                    }
                }
                continue;
            }
            float rate = 0;
            if (treated) {
                rate = p.keep_alive ? 0 : p.medical_gain;
            } else if (!p.stable) {
                rate = -p.injured_drain;
            }
            rate -= p.bleeding * std::max(rules_.bleed_life_factor, 0.0f);
            if (p.contamination) {
                rate -= p.contamination_drain;
            }
            p.life = std::clamp(p.life + rate * dt, 0.0f, p.max_life);
            if (p.life <= 0) {
                start_dying(p, events);
                continue;
            }
            if (treated && !p.keep_alive && !p.stable && p.life >= p.max_life) {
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
            if (p.contamination && p.contamination_drain > 0) {
                p.health = std::max(0.0f, p.health - p.contamination_drain * dt);
                if (p.health <= 0) {
                    const InjuryReason r = (p.contamination & kContamAtomic)     ? InjuryReason::ContamAtomic
                                           : (p.contamination & kContamChemical) ? InjuryReason::ContamChemical
                                                                                 : InjuryReason::ContamBiological;
                    injure(p.id, r, events);
                }
            }
        }
    }
}

} // namespace oe::sim
