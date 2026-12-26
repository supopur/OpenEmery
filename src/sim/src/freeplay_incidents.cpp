// Free play incidents involving a single patient, a local fire, or both.
#include "oe/sim/simulation.hpp"

#include "oe/sim/queries.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {

struct MedicalCall {
    std::string_view type;
    float life_fraction;
    bool adults_only;
};

constexpr MedicalCall kMedicalCalls[] = {
    {"EFPEventHeartAttack", 0.25f, true},
    {"EFPEventStroke", 0.25f, true},
    {"EFPEventCirculatoryCollapse", 0.5f, true},
    {"EFPEventFoodPoisoning", 0.5f, false},
    {"EFPEventFall", 0.75f, false},
    {"EFPEventShock", 0.75f, false},
};

bool adult(const model::UnitPrototype* unit) {
    if (!unit || !unit->person) return true;
    const auto gender = unit->person->gender;
    return gender == 0 || gender == 1;
}

// Ordinary fires draw a single point and can miss. A short circuit draws
// from the usable outdoor points only, independently of the injury roll.
FireId ignition_point(const FireSystem& fire, ObjectId id, bool circuit, std::mt19937& rng) {
    const auto count = fire.num_fire_children(id);
    if (!count) return {};
    const auto first = circuit ? 0u : rng_index(rng, count);
    FireId chosen;
    std::size_t eligible = 0;
    for (auto i = first; i < (circuit ? count : first + 1); ++i) {
        const auto point = fire.fire_child(id, i);
        const auto info = fire.fire(point);
        if (!info || !info->active || info->inside || info->burnt_out || info->burning) continue;
        if (!circuit || !rng_index(rng, ++eligible)) chosen = point;
    }
    return chosen;
}

} // namespace

void Simulation::start_explosion(const model::FreeplayEventDef& def) {
    const bool gas = def.name == "EFPGasExplosion";
    const auto material = gas ? "gasexplosion" : "bombexplosion";
    ObjectId target;
    FireId point;
    std::size_t count = 0;
    for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
        if (world_.kind(slot) != ObjectKind::Object || world_.owner(slot) != kNoPlayer ||
            (world_.flags(slot) & (kHidden | kUnplaced))) continue;
        const auto id = world_.id(slot);
        if (fire_.num_fire_children(id) != 1 || fire_.destroyed(id) || fire_.is_burning(id) ||
            fire_.burn_status(id) == BurnStatus::FullBurned) continue;
        const auto child = fire_.fire_child(id, std::size_t{0});
        const auto info = fire_.fire(child);
        if (!info || !same_command_name(info->material, material) || rng_index(freeplay_.rng, ++count)) continue;
        target = id;
        point = child;
    }
    if (!target) return;

    // The marker material supplies the charge time and blast. A second area
    // explosion here would damage the surroundings twice.
    apply(CommandMessage{kSystemPlayer, cmd::SetFireValue{target, point, FireValue::Fuel, 1}});
    apply(CommandMessage{kSystemPlayer, cmd::SetFireValue{target, point, FireValue::Temperature, 0}});
    apply(CommandMessage{kSystemPlayer, cmd::SetFireValue{target, point, FireValue::Active, 1}});
    apply(CommandMessage{kSystemPlayer, cmd::Ignite{target, point, 0}});
    if (!fire_.is_burning(target)) return;
    auto call = def;
    if (!gas && rng_index(freeplay_.rng, 2) && def.supervisor_start == "ID_SUPERV_EVENT41")
        call.supervisor_start = "ID_SUPERV_EVENT42";
    const auto clip = (gas ? 5u : 3u) + rng_index(freeplay_.rng, 2);
    const auto pos = world_.position(world_.slot(target));
    apply(CommandMessage{kSystemPlayer,
                         cmd::PlaySound{"mod:Audio/FX/destruction/explosion0" + std::to_string(clip) + ".wav",
                                        pos, true, false, 5.f, {}}});
    if (const auto id = announce_freeplay_event(call, target, pos))
        freeplay_.patients[id] = {{}, target};
}

void Simulation::start_hail(const model::FreeplayEventDef& def) {
    auto count = [&](const char* minimum, const char* maximum) {
        const int low = std::clamp(def.param_int(minimum, 1), 0, 64);
        const int high = std::clamp(def.param_int(maximum, 1), low, 64);
        return high > low ? low + static_cast<int>(rng_index(freeplay_.rng, high - low)) : low;
    };
    const int people = count("MinVictims", "MaxVictims");
    const int cars = count("MinDamagedVehicles", "MaxDamagedVehicles");
    if (!people && !cars) return;
    auto& hail = freeplay_.hail.emplace();
    hail.definition = def;
    hail.people_left = people;
    hail.cars_left = cars;
    constexpr double duration = 10;
    hail.next_person = time() + duration / std::max(1, people);
    hail.next_car = time() + duration / std::max(1, cars);
    freeplay_.hail_until = time() + duration;
    apply(CommandMessage{kSystemPlayer,
                         cmd::PlaySound{"mod:Audio/FX/misc/hailstorm.wav", {}, false, false, 10.f, {}}});
}

void Simulation::update_hail() {
    auto& hail = *freeplay_.hail;
    const auto now = time();
    const auto end = freeplay_.hail_until;
    if (now > end && hail.event && !hail.people_left && !hail.cars_left) return;

    // Space both schedules independently. A failed draw gets another chance
    // with the time still available. Drain the remaining draws on the final tick.
    auto advance = [&](int& left, double& next, auto hit) {
        if (left <= 0 || now <= next) return;
        if (now > end) {
            while (left > 0 && hit()) --left;
            left = 0;
        } else {
            if (hit()) --left;
            next = now + (end - now) / std::max(1, left);
        }
    };
    advance(hail.cars_left, hail.next_car, [&] {
        ObjectId car;
        std::size_t count = 0;
        for (const auto& m : world_.movers()) {
            if (world_.kind(m.slot) != ObjectKind::Vehicle || world_.owner(m.slot) != kNoPlayer ||
                (world_.flags(m.slot) & (kHidden | kUnplaced)) || m.loaded_on || m.airborne ||
                freeplay_.wrecks.contains(m.id) || fire_.destroyed(m.id) || fire_.is_smoking(m.id) ||
                !fire_.has_fire(m.id)) continue;
            if (!rng_index(freeplay_.rng, ++count)) car = m.id;
        }
        if (!car) return false;
        apply(CommandMessage{kSystemPlayer, cmd::StopMovement{car}});
        apply(CommandMessage{kSystemPlayer, cmd::SetFireValue{car, {}, FireValue::Energy, 0}});
        apply(CommandMessage{kSystemPlayer, cmd::SetFireValue{car, {}, FireValue::Smoking, 1}});
        constexpr std::uint32_t kTransportable = 16u; // OF_TRANSPORTABLE
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{car, object_flags(car) | kTransportable}});
        freeplay_.wrecks.insert(car);
        hail.cars.push_back(car);
        return true;
    });
    advance(hail.people_left, hail.next_person, [&] {
        ObjectId person;
        std::size_t count = 0;
        for (const auto& p : persons_.all()) {
            if (freeplay_.reserved_for_rescue(p.id) || !event_civilian(p.id)) continue;
            if (!rng_index(freeplay_.rng, ++count)) person = p.id;
        }
        if (!person) return false;
        apply(CommandMessage{kSystemPlayer, cmd::InjurePerson{person, InjuryReason::Unknown}});
        hail.people.push_back(person);
        return true;
    });
    if (hail.event || (hail.cars.empty() && now <= end)) return;
    // The first damaged vehicle anchors the call. If none was hit, use a
    // patient at the end of the storm, skipping an empty scene.
    for (const auto* group : {&hail.cars, &hail.people}) {
        for (const auto id : *group) {
            if (!world_.exists(id)) continue;
            hail.event = announce_freeplay_event(hail.definition, id, world_.position(world_.slot(id)));
            if (hail.event) return;
        }
    }
    for (const auto car : hail.cars) freeplay_.wrecks.erase(car);
    for (const auto id : hail.people) freeplay_.rescued.erase(id);
    freeplay_.hail.reset();
}

bool Simulation::hail_finished(bool& success) {
    auto& hail = *freeplay_.hail;
    bool pending = time() <= freeplay_.hail_until;
    bool wreck = false;
    for (const auto car : hail.cars) {
        if (!world_.exists(car)) continue;
        wreck |= fire_.destroyed(car);
        pending |= fire_.is_smoking(car);
    }
    for (const auto id : hail.people) {
        const auto* p = persons_.find(id);
        if (!p || freeplay_.rescued.contains(id)) continue;
        if (p->dead && hail.fail_at < 0)
            hail.fail_at = time() + 0.9 * std::max(0.f, setup_.freeplay_params->cleanup.wait_min);
        pending |= p->injured || p->dead;
    }
    if (hail.fail_at >= 0 && (wreck || time() >= hail.fail_at)) {
        success = false;
        return true;
    }
    return !pending && !wreck;
}

bool Simulation::try_patient_or_fire_call(const model::FreeplayEventDef& def) {
    auto& rng = freeplay_.rng;
    for (const auto& rule : kMedicalCalls) {
        if (def.name != rule.type) continue;
        ObjectId patient;
        std::size_t count = 0;
        for (const auto& p : persons_.all()) {
            const auto* mover = world_.mover(p.id);
            if (!mover || freeplay_.reserved_for_rescue(p.id) || !event_civilian(p.id, mover->house) ||
                (rule.adults_only && !adult(unit(p.id)))) continue;
            if (rng_index(rng, ++count) == 0) patient = p.id;
        }
        if (!patient) return true;
        const float life = persons_.find(patient)->max_life * rule.life_fraction;
        apply(CommandMessage{kSystemPlayer, cmd::InjurePerson{patient, InjuryReason::Unknown}});
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonValue{patient, PersonValue::Life, life}});
        const auto pos = world_.position(world_.slot(patient));
        if (const auto id = announce_freeplay_event(def, patient, pos))
            freeplay_.patients[id] = {patient, {}};
        return true;
    }

    if (def.name == "EFPEventFlashStrike") {
        // Even a strike in an empty area lights up the sky.
        apply(CommandMessage{kSystemPlayer, cmd::FlashNow{}});
        const float radius = def.param_float("DamageRadius", 5);
        if (!std::isfinite(radius) || radius < 0) return true;
        const int rounds = std::clamp(def.param_int("SearchDamageRounds", 1), 0, 1024);
        const auto origin = grid_.origin();
        const float width = grid_.cell_size() * static_cast<float>(grid_.width());
        const float height = grid_.cell_size() * static_cast<float>(grid_.height());
        // A fire point can be on the edge of a building whose centre is outside the strike.
        const auto& index = world_.spatial();
        const float reach = std::max(index.max_reach(SpatialGroup::House), index.max_reach(SpatialGroup::Object));
        QueryFilter filter;
        filter.kinds = kQueryPersons | kQueryObjects | kQueryHouses;
        std::vector<QueryHit> hits;
        std::vector<ObjectId> fires;
        for (int n = 0; n < rounds; ++n) {
            Vec3 strike{origin.x + width * static_cast<float>(rng_unit(rng)),
                        origin.y + height * static_cast<float>(rng_unit(rng)), 0};
            query_radius(world_, strike, radius + reach, filter, hits);
            ObjectId target;
            for (const auto& hit : hits) {
                const auto slot = world_.slot(hit.id);
                if (world_.owner(slot) != kNoPlayer || (world_.flags(slot) & (kHidden | kUnplaced))) continue;
                if (world_.kind(slot) == ObjectKind::Person) {
                    if (hit.distance_sq > radius * radius || !event_civilian(hit.id) ||
                        freeplay_.reserved_for_rescue(hit.id)) continue;
                    apply(CommandMessage{kSystemPlayer, cmd::InjurePerson{hit.id, InjuryReason::Energy}});
                    target = hit.id;
                    continue;
                }
                bool lit = false;
                const auto count = fire_.num_fire_children(hit.id);
                for (std::size_t i = 0; i < count; ++i) {
                    const auto point = fire_.fire_child(hit.id, i);
                    const auto info = fire_.fire(point);
                    if (!info || info->inside || !info->active || info->burning || info->burnt_out ||
                        distance_xy(strike, info->position) > radius) continue;
                    apply(CommandMessage{kSystemPlayer, cmd::Ignite{hit.id, point, 0}});
                    if (fire_.is_burning(hit.id)) lit = true;
                }
                if (lit) {
                    fires.push_back(hit.id);
                    target = hit.id;
                }
            }
            if (!target) continue;
            strike.z = ground_height(strike.x, strike.y);
            // The final hit selects the objective, even when the bolt hit several objects.
            if (const auto id = announce_freeplay_event(def, target, strike)) {
                if (persons_.find(target)) {
                    freeplay_.patients[id] = {target, {}};
                } else {
                    freeplay_.casualties[id] = {};
                    freeplay_.quake_fires[id] = std::move(fires);
                }
            }
            break;
        }
        return true;
    }

    const bool circuit = def.name == "EFPEventShortCircuit";
    const bool cigarette = def.name == "EFPEventCigarette" || def.name == "EFPEventCigaretteNoHouses";
    if (!circuit && !cigarette && def.name != "EFPRandomFire" && def.name != "EFPRandomFireNoHouses")
        return false;

    const bool props_only = def.name.ends_with("NoHouses");
    const bool occupied = circuit && rng_index(rng, 5) == 0;
    auto eligible = [&](std::uint32_t slot) {
        const auto kind = world_.kind(slot);
        if (circuit) {
            if (kind != (occupied ? ObjectKind::OpenHouse : ObjectKind::House)) return false;
        } else if (kind != ObjectKind::Object &&
                   (props_only || (kind != ObjectKind::House && kind != ObjectKind::OpenHouse))) {
            return false;
        }
        const auto id = world_.id(slot);
        if (world_.owner(slot) != kNoPlayer || (world_.flags(slot) & (kHidden | kUnplaced)) ||
            freeplay_.wrecks.contains(id) || fire_.destroyed(id) || fire_.is_burning(id) ||
            fire_.burn_status(id) == BurnStatus::FullBurned) return false;
        if (occupied) {
            const auto* u = unit(id);
            return u && u->has_ground_entrance();
        }
        return fire_.num_fire_children(id) != 0;
    };

    ObjectId target;
    std::size_t count = 0;
    if (cigarette) {
        // A pedestrian draws from all 128-unit cells touched by the drop area.
        // The configured distance is already in world units.
        const auto radius = def.param_float("MaxDropDistance", 50);
        if (!std::isfinite(radius) || radius < 0) return true;
        QueryFilter filter;
        filter.kinds = kQueryObjects;
        if (!props_only) filter.kinds |= kQueryHouses;
        std::vector<QueryHit> hits;
        for (const auto& p : persons_.all()) {
            if (!event_civilian(p.id) || !adult(unit(p.id))) continue;
            const auto at = world_.position(world_.slot(p.id));
            constexpr auto low = [](float x) { return std::floor(x / 128.f) * 128.f; };
            constexpr auto high = [](float x) {
                const float edge = (std::floor(x / 128.f) + 1) * 128.f;
                return std::nextafter(edge, edge - 1);
            };
            query_box(world_, {low(at.x - radius), low(at.y - radius), 0},
                      {high(at.x + radius), high(at.y + radius), 0}, filter, hits);
            std::size_t fuels = 0;
            ObjectId fuel;
            for (const auto& hit : hits) {
                if (eligible(world_.slot(hit.id)) && rng_index(rng, ++fuels) == 0) fuel = hit.id;
            }
            if (fuel && rng_index(rng, ++count) == 0) target = fuel;
        }
    } else {
        for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
            if (eligible(slot) && rng_index(rng, ++count) == 0) target = world_.id(slot);
        }
    }
    if (!target) return true;

    auto chance = [&](const char* name) {
        const float percent = def.param_float(name, 50);
        return rng_unit(rng) * 100 < std::clamp(percent, 0.f, 100.f);
    };
    ObjectId burning, patient;
    if (!circuit || chance("BurnHouse")) {
        if (const auto point = ignition_point(fire_, target, circuit, rng)) {
            apply(CommandMessage{kSystemPlayer, cmd::Ignite{target, point, 0}});
            if (fire_.is_burning(target)) burning = target;
        }
    }
    if (occupied && chance("InjureInhousePersons")) {
        std::size_t residents = 0;
        for (const auto& p : persons_.all()) {
            if (event_civilian(p.id, target) && rng_index(rng, ++residents) == 0) patient = p.id;
        }
        if (patient) apply(CommandMessage{kSystemPlayer, cmd::InjurePerson{patient, InjuryReason::Unknown}});
    }
    if (!burning && !patient) return true;

    // Preserve custom supervisor messages. The standard sets vary with the incident.
    auto call = def;
    if (circuit && patient && def.supervisor_start == "ID_SUPERV_EVENT03")
        call.supervisor_start = burning ? "ID_SUPERV_EVENT05" : "ID_SUPERV_EVENT04";
    if (cigarette && def.supervisor_start == "ID_SUPERV_EVENT28")
        call.supervisor_start = "ID_SUPERV_EVENT" + std::to_string(28 + rng_index(rng, 4));
    if (!circuit && !cigarette && def.supervisor_start == "ID_SUPERV_EVENT33")
        call.supervisor_start = "ID_SUPERV_EVENT" + std::to_string(33 + rng_index(rng, 3));
    if (const auto id = announce_freeplay_event(call, target, world_.position(world_.slot(target))))
        freeplay_.patients[id] = {patient, burning};
    return true;
}

bool Simulation::patient_call_finished(FreeplayState::PatientCall& call, bool& success) {
    if (const auto* p = persons_.find(call.patient); p && !freeplay_.rescued.contains(call.patient)) {
        if (!p->dead) return false;
        success = false;
        return remove_dead_after_delay(call.patient, call.fail_at);
    }
    success = call.fail_at < 0;
    return !call.fire || !world_.exists(call.fire) || !fire_.is_burning(call.fire);
}

} // namespace oe::sim
