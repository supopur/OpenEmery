#include "oe/sim/freeplay.hpp"

#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <random>
#include <string_view>
#include <variant>
#include <vector>

namespace oe::sim {
namespace {

bool is_fire_event(std::string_view type) {
    return type == "EFPRandomFire" || type == "EFPEventCigarette" || type == "EFPForestFire" ||
           type == "EFPGasExplosion" || type == "EFPEventShortCircuit";
}

bool is_medical_event(std::string_view type) {
    return type == "EFPEventFall" || type == "EFPEventShock" || type == "EFPEventCirculatoryCollapse" ||
           type == "EFPEventFoodPoisoning" || type == "EFPEventHeartAttack" || type == "EFPEventStroke" ||
           type == "EFPElectricShock";
}

bool is_hazmat_event(std::string_view type) {
    return type == "EFPBirdFlu" || type == "EFPRadioactiveCloud";
}

bool is_accident_event(std::string_view type) {
    return type == "EFPEventCarAccident" || type == "EFPEventCivilcarDefect";
}

bool is_crime_event(std::string_view type) {
    return type == "EFPRowdy" || type == "EFPRunningAmok" || type == "EFPBecomingMurderer" ||
           type == "EFPPickpocketing" || type == "EFPEventShopLifting" || type == "EFPEventCarTheft" ||
           type == "EFPArsonist" || type == "EFPDemonstration" || type == "EFPBankRobbery" ||
           type == "EFPBomber" || type == "EFPHostageTaking" || type == "EFPRiotMob" ||
           type == "EFPPunchFest" || type == "EFPRabidDog" || type == "EFPSniper";
}

// std::uniform_*_distribution gives different numbers on libc++, libstdc++ and MSVC; the
// engines of std::mt19937 do not. Map the raw output ourselves so a seed means the same everywhere.
double rng_unit(std::mt19937& rng) {
    return static_cast<double>(rng()) / 4294967296.0; // [0, 1)
}

std::size_t rng_index(std::mt19937& rng, std::size_t count) {
    return std::min(count - 1, static_cast<std::size_t>(rng_unit(rng) * static_cast<double>(count)));
}

} // namespace

bool Simulation::apply_freeplay(const CommandMessage& msg) {
    if (std::holds_alternative<cmd::SetEventFrequency>(msg.command) ||
        std::holds_alternative<cmd::ShowFreeplayEvent>(msg.command) ||
        std::holds_alternative<cmd::FinishFreeplayEvent>(msg.command)) {
        if (msg.issuer != kSystemPlayer) { // the game and its scripts only, never a client
            events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint8_t>(msg.command.index()),
                                                     "only the game may do this"});
            return true;
        }
    } else {
        return false;
    }
    if (const auto* c = std::get_if<cmd::SetEventFrequency>(&msg.command)) {
        freeplay_.event_frequency_factor = std::isfinite(c->factor) ? std::max(0.0f, c->factor) : 1.0f;
        return true;
    }
    if (const auto* c = std::get_if<cmd::ShowFreeplayEvent>(&msg.command)) {
        if (c->key.empty()) {
            return true;
        }
        const std::int32_t id = freeplay_.next_event_id++;
        freeplay_.active_events.push_back(
            ActiveFreeplayEvent{id, c->key, c->position, c->type, kNoObject, c->worth});
        push_message(MessageKind::Ticker, kNoObject, c->key, -1.0f, {1, 1, 1});
        return true;
    }
    if (const auto* c = std::get_if<cmd::FinishFreeplayEvent>(&msg.command)) {
        const auto it = std::find_if(freeplay_.active_events.begin(), freeplay_.active_events.end(),
                                     [&](const ActiveFreeplayEvent& e) { return e.id == c->id; });
        if (it == freeplay_.active_events.end()) {
            return true;
        }
        if (c->success) {
            freeplay_.score += c->score;
        } else {
            freeplay_.score -= c->score;
        }
        freeplay_.active_events.erase(it);
        return true;
    }
    return false;
}

float Simulation::freeplay_chaos_rating(const model::FreeplayRatingWeights& w) const {
    float rating = 0.0f;
    for (std::uint32_t s = 0; s < world_.size(); ++s) {
        const ObjectId id = world_.id(s);
        const ObjectKind k = world_.kind(s);
        if (fire_.is_burning(id)) {
            if (k == ObjectKind::House || k == ObjectKind::OpenHouse) {
                rating += w.burning_houses;
            } else {
                rating += w.burning_objects;
            }
        }
    }
    for (const PersonState& p : persons_.all()) {
        if (p.dead) {
            rating += w.dead_persons;
        } else if (p.injured) {
            rating += w.injured_persons;
        }
        if (p.contaminated > 0) {
            rating += w.contaminated_persons;
        }
        if (p.behaviour == PersonBehaviour::GangsterFlee ||
            p.behaviour == PersonBehaviour::GangsterFight ||
            p.behaviour == PersonBehaviour::GangsterShoot) {
            rating += w.gangsters;
        }
    }
    return rating;
}

void Simulation::update_freeplay() {
    if (!setup_.freeplay || !setup_.freeplay_params) {
        return;
    }
    const model::FreeplayParams& params = *setup_.freeplay_params;

    // Auto-complete director-spawned events when their primary target is resolved.
    for (std::size_t i = 0; i < freeplay_.active_events.size();) {
        const ActiveFreeplayEvent& ev = freeplay_.active_events[i];
        if (!ev.target) {
            ++i;
            continue;
        }
        bool resolved = false;
        if (!world_.exists(ev.target)) {
            resolved = true;
        } else if (is_fire_event(ev.type)) {
            resolved = !fire_.is_burning(ev.target);
        } else if (is_medical_event(ev.type) || is_hazmat_event(ev.type)) {
            const PersonState* p = persons_.find(ev.target);
            resolved = !p || (!p->injured && !p->dead && p->contaminated == 0);
        } else if (is_crime_event(ev.type)) {
            const PersonState* p = persons_.find(ev.target);
            resolved = !p || p->arrested || p->dead;
        } else if (is_accident_event(ev.type)) {
            resolved = !fire_.is_burning(ev.target);
        }
        if (resolved) {
            const std::int32_t id = ev.id;
            const std::int32_t worth = ev.worth;
            apply(CommandMessage{kSystemPlayer, cmd::FinishFreeplayEvent{id, true, worth}});
            continue;
        }
        ++i;
    }

    if (freeplay_.event_frequency_factor <= 0.0f) {
        return;
    }
    const double now = time();
    if (now < static_cast<double>(params.initial_event_wait_duration)) {
        return;
    }
    if (freeplay_chaos_rating(params.rating.weights) >= params.rating.upper_limit_hard) {
        return;
    }
    if (now - freeplay_.last_event_time < static_cast<double>(freeplay_.next_min_gap)) {
        return;
    }

    double total_freq = 0.0;
    std::vector<const model::FreeplayEventDef*> candidates;
    for (const auto& ev : params.events) {
        if (ev.enabled && ev.average_frequency > 0.0f) {
            candidates.push_back(&ev);
            total_freq += static_cast<double>(ev.average_frequency);
        }
    }
    if (candidates.empty() || total_freq <= 0.0) {
        return;
    }

    const bool idle_timeout =
        freeplay_.active_events.empty() && (now - freeplay_.last_event_time) >= static_cast<double>(params.max_idle_duration);
    if (!idle_timeout) {
        const double boost = freeplay_.first_spawned ? 1.0 : static_cast<double>(params.initial_event_frequency_boost);
        const double rate = (total_freq / 600.0) * static_cast<double>(freeplay_.event_frequency_factor) * boost;
        const double prob = 1.0 - std::exp(-rate * static_cast<double>(dt_));
        if (rng_unit(freeplay_.rng) >= prob) {
            return;
        }
    }

    // Weighted random pick.
    double r = rng_unit(freeplay_.rng) * total_freq;
    const model::FreeplayEventDef* chosen = candidates.back();
    for (const auto* c : candidates) {
        r -= static_cast<double>(c->average_frequency);
        if (r <= 0.0) {
            chosen = c;
            break;
        }
    }

    spawn_freeplay_event(*chosen, params);
}

void Simulation::spawn_freeplay_event(const model::FreeplayEventDef& def,
                                      const model::FreeplayParams& params) {
    ObjectId target;
    Vec3 pos{};
    if (!roads_.nodes().empty()) {
        pos = roads_.nodes()[rng_index(freeplay_.rng, roads_.nodes().size())];
    }

    auto pick_civilian = [&]() -> ObjectId {
        std::vector<ObjectId> pool;
        for (const PersonState& p : persons_.all()) {
            const std::uint32_t s = world_.slot(p.id);
            if (s == World::kNoSlot || world_.owner(s) != kNoPlayer) continue;
            if (p.dead || p.injured || p.arrested) continue;
            pool.push_back(p.id);
        }
        if (!pool.empty()) {
            return pool[rng_index(freeplay_.rng, pool.size())];
        }
        const ObjectId id = world_.next_id();
        apply(CommandMessage{kSystemPlayer, cmd::Spawn{ObjectKind::Person, "", "civilian", pos, 0.0f, kNoPlayer}});
        return world_.exists(id) ? id : kNoObject;
    };

    if (is_fire_event(def.name)) {
        std::vector<ObjectId> burnables;
        for (std::uint32_t s = 0; s < world_.size(); ++s) {
            const ObjectId id = world_.id(s);
            if (world_.owner(s) != kNoPlayer) continue;
            if (fire_.max_energy(id) > 0.0f && !fire_.is_burning(id)) {
                burnables.push_back(id);
            }
        }
        if (!burnables.empty()) {
            target = burnables[rng_index(freeplay_.rng, burnables.size())];
            pos = world_.position(world_.slot(target));
            apply(CommandMessage{kSystemPlayer, cmd::Ignite{target, {}, 0.0f}});
            if (def.name == "EFPGasExplosion") {
                apply(CommandMessage{kSystemPlayer, cmd::ExplodeAt{pos, 2000.0f, 300.0f}});
            }
        }
    } else if (is_medical_event(def.name) || is_hazmat_event(def.name)) {
        target = pick_civilian();
        if (target) {
            pos = world_.position(world_.slot(target));
            if (is_hazmat_event(def.name)) {
                apply(CommandMessage{kSystemPlayer, cmd::Contaminate{target, InjuryReason::ContamChemical, 1}});
            } else {
                apply(CommandMessage{kSystemPlayer, cmd::InjurePerson{target, InjuryReason::Other, 100.0f}});
            }
        }
    } else if (is_accident_event(def.name)) {
        std::vector<ObjectId> vehicles;
        for (std::uint32_t s = 0; s < world_.size(); ++s) {
            if (world_.kind(s) == ObjectKind::Vehicle && world_.owner(s) == kNoPlayer) {
                vehicles.push_back(world_.id(s));
            }
        }
        if (!vehicles.empty()) {
            target = vehicles[rng_index(freeplay_.rng, vehicles.size())];
            pos = world_.position(world_.slot(target));
            if (fire_.max_energy(target) > 0.0f) {
                apply(CommandMessage{kSystemPlayer, cmd::Ignite{target, {}, 0.0f}});
            }
        }
    } else if (is_crime_event(def.name)) {
        target = pick_civilian();
        if (target) {
            pos = world_.position(world_.slot(target));
            const PersonBehaviour beh = (def.name == "EFPRunningAmok" || def.name == "EFPSniper")
                                            ? PersonBehaviour::GangsterShoot
                                            : PersonBehaviour::GangsterFlee;
            apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{target, beh}});
        }
    }

    const std::string key = def.supervisor_start.empty() ? def.name : def.supervisor_start;
    const std::int32_t id = freeplay_.next_event_id;
    apply(CommandMessage{kSystemPlayer, cmd::ShowFreeplayEvent{key, pos, def.name, def.worth}});
    if (!freeplay_.active_events.empty() && freeplay_.active_events.back().id == id) {
        freeplay_.active_events.back().target = target;
    }

    freeplay_.last_event_time = time();
    freeplay_.next_min_gap = std::max(0.0f, params.min_duration_between_events + def.min_duration_offset);
    freeplay_.first_spawned = true;
}

} // namespace oe::sim
