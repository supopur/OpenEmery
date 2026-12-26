// Free play medical calls, fires and area hazards.
#include "oe/sim/simulation.hpp"

#include "oe/sim/queries.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {

constexpr std::uint32_t kUsable = 4;
constexpr std::string_view kBoxPrefix = "ebox";

// The earthquake and hail trackers schedule two independent kinds of damage.
// Retry a missed draw over the remaining time and flush leftovers at the deadline.
template <class Hit>
void advance_damage(double now, double end, int& left, double& next, Hit hit) {
    if (left <= 0 || now <= next) return;
    if (now > end) {
        while (left > 0 && hit()) --left;
        left = 0;
    } else {
        if (hit()) --left;
        next = now + (end - now) / std::max(1, left);
    }
}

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

ObjectId Simulation::explosion_marker(bool gas) {
    const auto material = gas ? "gasexplosion" : "bombexplosion";
    ObjectId target;
    std::size_t count = 0;
    for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
        if (world_.kind(slot) != ObjectKind::Object || world_.owner(slot) != kNoPlayer ||
            (world_.flags(slot) & (kHidden | kUnplaced))) continue;
        const auto id = world_.id(slot);
        if (fire_.num_fire_children(id) != 1 || fire_.destroyed(id) || fire_.is_burning(id) ||
            fire_.burn_status(id) == BurnStatus::FullBurned) continue;
        const auto child = fire_.fire_child(id, std::size_t{0});
        const auto info = fire_.fire(child);
        if (!info || !same_command_name(info->material, material)) continue;
        if (std::ranges::any_of(freeplay_.incidents, [id](const auto& entry) {
                return entry.second.charge == id;
            })) continue;
        if (!rng_index(freeplay_.rng, ++count)) target = id;
    }
    return target;
}

bool Simulation::ignite_charge(ObjectId target) {
    if (!world_.exists(target) || fire_.num_fire_children(target) != 1 || fire_.destroyed(target) ||
        fire_.burn_status(target) == BurnStatus::FullBurned) return false;
    const auto point = fire_.fire_child(target, std::size_t{0});

    // The marker material supplies the charge time and blast. A second area
    // explosion here would damage the surroundings twice.
    apply(CommandMessage{kSystemPlayer, cmd::SetFireValue{target, point, FireValue::Fuel, 1}});
    apply(CommandMessage{kSystemPlayer, cmd::SetFireValue{target, point, FireValue::Temperature, 0}});
    apply(CommandMessage{kSystemPlayer, cmd::SetFireValue{target, point, FireValue::Active, 1}});
    apply(CommandMessage{kSystemPlayer, cmd::Ignite{target, point, 0}});
    return fire_.is_burning(target);
}

void Simulation::start_explosion(const model::FreeplayEventDef& def) {
    const bool gas = def.name == "EFPGasExplosion";
    const auto target = explosion_marker(gas);
    if (!target) return;
    fire_.watch_blast(target);
    if (!ignite_charge(target)) {
        fire_.forget_blast(target);
        return;
    }
    auto call = def;
    if (!gas && rng_index(freeplay_.rng, 2) && def.supervisor_start == "ID_SUPERV_EVENT41")
        call.supervisor_start = "ID_SUPERV_EVENT42";
    const auto pos = world_.position(world_.slot(target));
    const auto& sounds = gas ? setup_.gas_explosions : setup_.bomb_explosions;
    // Keep the director's random sequence independent of missing audio.
    const auto choice = rng_index(freeplay_.rng, std::max<std::size_t>(1, sounds.size()));
    if (!sounds.empty()) {
        const auto& [path, seconds] = sounds[choice];
        apply(CommandMessage{kSystemPlayer, cmd::PlaySound{path, pos, true, false, seconds, {}}});
    }
    if (const auto id = announce_freeplay_event(call, target, pos))
        freeplay_.patients[id] = {{}, target, -1, true};
    else
        fire_.forget_blast(target);
}

void Simulation::start_earthquake(const model::FreeplayEventDef& def) {
    auto count = [&](const char* key, float fallback) {
        const float mean = def.param_float(key, fallback);
        if (!std::isfinite(mean) || mean <= 0) return 0;
        const double scale = 0.75 + 0.5 * rng_unit(freeplay_.rng);
        return static_cast<int>(std::round(std::min(64.0, scale * mean)));
    };
    const float duration = std::clamp(def.param_float("CameraShakeDuration", 5), 0.f, 600.f);
    if (!std::isfinite(duration)) return;
    auto& q = freeplay_.earthquake.emplace();
    q.definition = def;
    q.fires_left = count("AverageNumberOfBurningHouses", 3);
    q.people_left = count("AverageNumberOfInjuredPersons", 8);
    q.end = time() + duration;
    q.next_fire = time() + static_cast<double>(duration) / std::max(1, q.fires_left);
    q.next_person = time() + static_cast<double>(duration) / std::max(1, q.people_left);
    apply(CommandMessage{kSystemPlayer, cmd::CameraShake{def.param_float("CameraShakeStrength", 20), duration}});
    apply(CommandMessage{kSystemPlayer,
                         cmd::PlaySound{"mod:Audio/FX/misc/earthquake.wav", {}, false, false, 10.f, {}}});
}

void Simulation::update_earthquake() {
    auto& q = *freeplay_.earthquake;
    const auto now = time();
    if (q.event && !q.fires_left && !q.people_left) return;
    advance_damage(now, q.end, q.fires_left, q.next_fire, [&] {
        // Prefer ordinary buildings, falling back to whichever type this map has.
        const auto first = rng_index(freeplay_.rng, 5) ? ObjectKind::House : ObjectKind::OpenHouse;
        ObjectId building;
        FireId point;
        std::size_t count = 0;
        for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
            const auto kind = world_.kind(slot);
            if ((kind != ObjectKind::House && kind != ObjectKind::OpenHouse) ||
                world_.owner(slot) != kNoPlayer || (world_.flags(slot) & (kHidden | kUnplaced))) continue;
            const auto id = world_.id(slot);
            if (fire_.burn_status(id) == BurnStatus::FullBurned || !fire_.has_fire(id)) continue;
            if (building && world_.kind(world_.slot(building)) == first && kind != first) continue;
            FireId child;
            std::size_t points = 0;
            for (std::size_t n = 0; n < fire_.num_fire_children(id); ++n) {
                const auto f = fire_.fire_child(id, n);
                const auto info = fire_.fire(f);
                if (info && info->active && info->fuel > 0 && !info->burnt_out && !info->burning &&
                    !rng_index(freeplay_.rng, ++points)) child = f;
            }
            if (!child) continue;
            if (building && world_.kind(world_.slot(building)) != kind) count = 0;
            if (!rng_index(freeplay_.rng, ++count)) {
                building = id;
                point = child;
            }
        }
        if (!building) return false;
        apply(CommandMessage{kSystemPlayer, cmd::Ignite{building, point, 0}});
        if (!fire_.is_burning(building)) return false;
        q.buildings.push_back(building);
        return true;
    });
    advance_damage(now, q.end, q.people_left, q.next_person, [&] {
        ObjectId person;
        std::size_t count = 0;
        for (const auto& p : persons_.all()) {
            const auto* mover = world_.mover(p.id);
            if (!mover || freeplay_.reserved_for_rescue(p.id) || !event_civilian(p.id, mover->house)) continue;
            if (!rng_index(freeplay_.rng, ++count)) person = p.id;
        }
        if (!person) return false;
        apply(CommandMessage{kSystemPlayer, cmd::InjurePerson{person, InjuryReason::Unknown}});
        q.people.push_back(person);
        return true;
    });
    if (q.event || (q.buildings.empty() && now <= q.end)) return;
    for (const auto* group : {&q.buildings, &q.people}) {
        for (const auto id : *group) {
            if (!world_.exists(id)) continue;
            q.event = announce_freeplay_event(q.definition, id, world_.position(world_.slot(id)));
            if (q.event) return;
        }
    }
    for (const auto id : q.people) freeplay_.rescued.erase(id);
    freeplay_.earthquake.reset();
}

bool Simulation::disaster_patients_pending(const std::vector<ObjectId>& people, double& fail_at) const {
    bool pending = false;
    for (const auto id : people) {
        const auto* p = persons_.find(id);
        if (!p || freeplay_.rescued.contains(id)) continue;
        pending = true;
        if (p->dead && fail_at < 0)
            fail_at = time() + 0.9 * std::max(0.f, setup_.freeplay_params->cleanup.wait_min);
    }
    return pending || fail_at >= 0;
}

bool Simulation::earthquake_finished(bool& success) {
    auto& q = *freeplay_.earthquake;
    bool pending = disaster_patients_pending(q.people, q.fail_at);
    bool burnt = false;
    for (const auto id : q.buildings) {
        if (!world_.exists(id)) continue;
        if (fire_.is_burning(id)) pending = true;
        if (fire_.burn_status(id) == BurnStatus::FullBurned) burnt = true;
    }
    if ((q.fail_at >= 0 && time() >= q.fail_at) || burnt) {
        success = false;
        return true;
    }
    return time() > q.end && !pending;
}

void Simulation::start_electric_shock(const model::FreeplayEventDef& def) {
    const float radius = def.param_float("AreaRadius", 250);
    if (!std::isfinite(radius) || radius < 0) return;
    ObjectId box;
    std::size_t count = 0;
    for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
        if (world_.kind(slot) != ObjectKind::Object || (world_.flags(slot) & (kHidden | kUnplaced))) continue;
        const auto id = world_.id(slot);
        const auto name = std::string_view(world_.name(slot));
        if (!same_command_name(name.substr(0, kBoxPrefix.size()), kBoxPrefix) ||
            (object_flags(id) & kUsable) || fire_.destroyed(id) || fire_.is_burning(id)) continue;
        if (!rng_index(freeplay_.rng, ++count)) box = id;
    }
    if (!box) return;
    const auto event = announce_freeplay_event(def, box, world_.position(world_.slot(box)));
    if (!event) return;
    auto& fault = freeplay_.electrical.emplace();
    fault.box = box;
    fault.event = event;
    fault.radius = std::min(radius, 100000.f);
    fault.next_spark = time() + 10 + 5 * rng_unit(freeplay_.rng);
    apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{box, object_flags(box) | kUsable}});
}

void Simulation::disarm_electrical_box() {
    auto& fault = *freeplay_.electrical;
    if (fault.repaired) return;
    fault.repaired = true;
    if (world_.exists(fault.box))
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{fault.box, object_flags(fault.box) & ~kUsable}});
}

bool Simulation::update_electric_shock(bool& success) {
    auto& fault = *freeplay_.electrical;
    if (!fault.repaired) {
        const auto slot = world_.slot(fault.box);
        if (slot == World::kNoSlot || fire_.destroyed(fault.box)) {
            success = false;
            return true;
        }
        const auto pos = world_.position(slot);
        if (time() >= fault.next_spark) {
            apply(CommandMessage{kSystemPlayer, cmd::PlaySound{"mod:Audio/FX/misc/electricity01.wav",
                                                              pos, true, false, 2.048f, {}}});
            fault.next_spark = time() + 4 + 2.5 * rng_unit(freeplay_.rng);
        }
        QueryFilter filter;
        filter.kinds = kQueryPersons;
        auto& nearby = incident_hits_;
        query_radius(world_, pos, fault.radius, filter, nearby);
        for (const auto& hit : nearby) {
            const auto* p = persons_.find(hit.id);
            const auto* m = world_.mover(hit.id);
            if (!p || !m || p->dead || p->injured || p->carried_by || m->vehicle || m->house ||
                (world_.flags(m->slot) & kUnplaced) || world_.find_command(m->slot, "Use")) continue;
            const float life = p->max_life * 0.5f;
            apply(CommandMessage{kSystemPlayer, cmd::InjurePerson{hit.id, InjuryReason::Energy}});
            apply(CommandMessage{kSystemPlayer, cmd::SetPersonValue{hit.id, PersonValue::Life, life}});
            fault.patients.push_back(hit.id);
        }
    }
    const bool pending = disaster_patients_pending(fault.patients, fault.fail_at);
    if (fault.fail_at >= 0 && time() >= fault.fail_at) {
        success = false;
        return true;
    }
    return fault.repaired && !pending;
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

    advance_damage(now, end, hail.cars_left, hail.next_car, [&] {
        ObjectId car;
        std::size_t count = 0;
        for (const auto& m : world_.movers()) {
            if (world_.kind(m.slot) != ObjectKind::Vehicle || world_.owner(m.slot) != kNoPlayer ||
                (world_.flags(m.slot) & (kHidden | kUnplaced)) || m.loaded_on || m.airborne ||
                freeplay_.wrecks.contains(m.id) || fire_.destroyed(m.id) || fire_.is_smoking(m.id) ||
                !fire_.has_fire(m.id) || !m.passengers.empty() ||
                !m.transports.empty() || m.enclosed_person || m.chasing || reserved_vehicle(m.id)) continue;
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
    advance_damage(now, end, hail.people_left, hail.next_person, [&] {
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
        if (fire_.destroyed(car)) {
            wreck = true; // lost: nothing left to wait for once it is out
            pending |= fire_.is_burning(car);
        } else {
            pending |= fire_.is_smoking(car);
        }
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
    if (pending) return false;
    success = !wreck;
    return true;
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
            std::vector<ObjectId> people;
            fires.clear();
            for (const auto& hit : hits) {
                const auto slot = world_.slot(hit.id);
                if (world_.owner(slot) != kNoPlayer || (world_.flags(slot) & (kHidden | kUnplaced))) continue;
                if (world_.kind(slot) == ObjectKind::Person) {
                    if (hit.distance_sq > radius * radius || !event_civilian(hit.id) ||
                        freeplay_.reserved_for_rescue(hit.id)) continue;
                    apply(CommandMessage{kSystemPlayer, cmd::InjurePerson{hit.id, InjuryReason::Energy}});
                    target = hit.id;
                    people.push_back(hit.id);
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
            // The final hit marks the call; it stays open for every victim and fire of the bolt.
            if (const auto id = announce_freeplay_event(def, target, strike)) {
                freeplay_.casualties[id] = std::move(people);
                freeplay_.flash_fires[id] = std::move(fires);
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
    if (!call.fire) return true;
    if (call.blast_marker) {
        success = true;
        const auto* damage = fire_.blast_damage(call.fire);
        if (!damage) {
            success = false;
            return true;
        }
        bool pending = fire_.is_burning(call.fire) ||
                       disaster_patients_pending(damage->injured, call.fail_at);
        for (const auto id : damage->fires) {
            if (fire_.burn_status(id) == BurnStatus::FullBurned) success = false;
            pending |= fire_.is_burning(id);
        }
        if (call.fail_at >= 0 && time() >= call.fail_at) success = false;
        return !success || !pending;
    }
    if (!world_.exists(call.fire)) {
        success = false;
        return true;
    }
    if (fire_.burn_status(call.fire) == BurnStatus::FullBurned) success = false;
    return !fire_.is_burning(call.fire);
}

} // namespace oe::sim
