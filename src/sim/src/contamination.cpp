#include "oe/model/vehicle_type.hpp"
#include "oe/sim/crew.hpp"
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace oe::sim {
namespace {

// Legacy gameplay constants. See docs/sim.md, "Contamination".
constexpr float kContactRadius = 125.0f;
constexpr float kEmitterHeight = 50.0f;
constexpr float kDecontaminationSeconds = 10.0f;

InjuryReason injury_reason(cmd::ContaminationKind kind) {
    return static_cast<InjuryReason>(static_cast<unsigned>(InjuryReason::ContamAtomic) +
                                     static_cast<unsigned>(kind));
}

bool in_range(const World& world, const QueryHit& hit, Vec3 center, float radius, bool inclusive) {
    const float dz = world.position(world.slot(hit.id)).z - center.z;
    const float distance_sq = hit.distance_sq + dz * dz;
    return inclusive ? distance_sq <= radius * radius : distance_sq < radius * radius;
}

} // namespace

void Simulation::expose(ObjectId person, cmd::ContaminationKind kind) {
    const auto* p = persons_.find(person);
    const auto bit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(kind));
    if (!p || p->role == PersonRole::Animal || p->rescue_dog || (p->contamination & bit)) return;
    const float resistance = p->resistance[static_cast<std::size_t>(injury_reason(kind))];
    if (resistance >= 1.0f) return;

    // The legacy roll has 32768 possible results, including zero and one. Use the
    // world's deterministic generator instead of the platform C library's rand().
    constexpr unsigned kRollCount = 1u << 15;
    const auto roll = static_cast<unsigned>(random01() * kRollCount);
    constexpr float kScale = 1.0f / (kRollCount - 1);
    // Compare before rounding the scaled draw back to single precision.
    if (static_cast<double>(roll) * kScale > resistance) {
        persons_.contaminate(person, bit, true);
    }
}

void Simulation::expose_nearby(const cmd::ContaminationArea& area) {
    const auto slot = world_.slot(area.source);
    if (slot == World::kNoSlot || (world_.flags(slot) & kUnplaced)) return;
    const bool check = area.operation == cmd::AreaOperation::Check;
    const auto* source = world_.mover(area.source);
    if (!check && ((world_.flags(slot) & kHidden) || (source && source->vehicle))) return;
    if (const auto holder = attached_to(area.source); !check && holder && world_.exists(holder) &&
        world_.kind(world_.slot(holder)) != ObjectKind::Person) return;
    const auto center = world_.position(slot);
    QueryFilter filter;
    filter.kinds = kQueryPersons | kQueryHidden;
    query_radius(world_, center, area.radius, filter, exposure_hits_);
    for (const auto& hit : exposure_hits_) {
        const auto* p = persons_.find(hit.id);
        const auto* m = world_.mover(hit.id);
        if (!p || !m || m->vehicle || ((world_.flags(m->slot) & kHidden) && !m->house)) continue;
        // The persistent area only acts on uncontained, clean people. The explicit
        // script check calls exposure even if another kind is already present.
        if (!check && (p->contamination || p->carried_by)) continue;
        if (!check && source && source->house && source->house != m->house) continue;
        if (in_range(world_, hit, center, area.radius, true)) expose(hit.id, area.kind);
    }
}

void Simulation::contamination_step(Mover& emitter, const Action& action) {
    if (action.other && action.other != emitter.id) {
        const auto slot = world_.slot(action.other);
        if (slot == World::kNoSlot) {
            finish_action(emitter, false);
            return;
        }
        Vec3 at = world_.position(slot);
        at.z += kEmitterHeight;
        world_.set_position(emitter.slot, at);
        const auto* person = persons_.find(action.other);
        const auto* source = world_.mover(action.other);
        if ((person && person->carried_by) || (source && source->vehicle) || attached_to(action.other)) return;
    }
    if (!attached_to(emitter.id)) {
        expose_nearby({emitter.id, static_cast<cmd::ContaminationKind>(action.mode), action.radius});
    }
}

void Simulation::update_contamination() {
    // Person updates run in stable ID order. Only the first set kind spreads and
    // causes damage. Chemical contamination is not transmitted by proximity.
    QueryFilter filter;
    filter.kinds = kQueryPersons | kQueryHidden;
    for (const auto& p : persons_.all()) {
        if (!p.contamination || (!p.dead && p.injured && p.life <= 0)) continue;
        const auto* m = world_.mover(p.id);
        if (!m || (world_.flags(m->slot) & kUnplaced) ||
            ((world_.flags(m->slot) & kHidden) && !m->vehicle && !m->house)) continue;
        const auto kind = static_cast<cmd::ContaminationKind>(std::countr_zero(p.contamination));
        if (kind != cmd::ContaminationKind::Chemical && !m->vehicle) {
            const auto center = world_.position(m->slot);
            filter.exclude = p.id;
            query_radius(world_, center, kContactRadius, filter, exposure_hits_);
            for (const auto& hit : exposure_hits_) {
                const auto* other = world_.mover(hit.id);
                if (!other || other->vehicle || (!p.dead && other->house != m->house) ||
                    ((world_.flags(other->slot) & kHidden) && !other->house)) continue;
                if (in_range(world_, hit, center, kContactRadius, false)) expose(hit.id, kind);
            }
        }
        if (!p.injured && !p.dead) {
            persons_.damage_source() = {false, {}, 0, 0, true, {}, base_dt_};
            persons_.hurt(p.id, injury_reason(kind), p.contamination_drain * base_dt_, person_events_);
            persons_.damage_source() = {};
        }
    }
}

bool Simulation::is_dekon(ObjectId vehicle) const {
    return vehicle_type(vehicle) == model::vehicle_type::kDekonP;
}

bool Simulation::is_decontaminating(ObjectId vehicle) const {
    return decontamination_elapsed_.contains(vehicle) && world_.exists(vehicle) && is_dekon(vehicle);
}

bool Simulation::board_dekon(Mover& vehicle, Mover& entrant, const PersonState& person) {
    // A clean dog handler with a linked person uses a crew seat.
    const ObjectId companion = person.carrying ? person.carrying : person.leading;
    const bool crew = person.leading && !person.contamination &&
                      (has_person_task(unit(entrant.id), kDogHandlerTask) ||
                       has_crew_command(world_, entrant.slot, setup_.compat, "handler_orders", {"SendDog"}));
    // Check both spaces before detaching anyone, including the handler case.
    const auto places = companion ? 2u : 1u;
    if (vehicle.transports.size() + places > vehicle.max_transports ||
        (crew && vehicle.passengers.size() >= vehicle.max_passengers) || fire_.destroyed(vehicle.id)) {
        return false;
    }
    if (companion) {
        const auto* other = world_.mover(companion);
        if (!other || other->vehicle || companion == entrant.id) return false;
        put_in_transport(vehicle, companion);
    }
    // Preserve the entrant's own queue until the boarding action has completed.
    if (crew) {
        vehicle.passengers.push_back(entrant.id);
    } else {
        vehicle.transports.push_back(entrant.id);
        decontamination_elapsed_[vehicle.id] = 0;
    }
    entrant.house = kNoObject;
    entrant.vehicle = vehicle.id;
    entrant.speed = 0;
    world_.set_flags(entrant.slot, (world_.flags(entrant.slot) | kHidden | kInVehicle) & ~kInHouse);
    world_.set_position(entrant.slot, world_.position(vehicle.slot));
    events_.push_back(event::EnteredVehicle{entrant.id, vehicle.id});
    return true;
}

void Simulation::update_decontamination() {
    for (auto it = decontamination_elapsed_.begin(); it != decontamination_elapsed_.end();) {
        const auto* vehicle = world_.mover(it->first);
        if (!vehicle || !is_dekon(it->first) || fire_.destroyed(it->first)) {
            it = decontamination_elapsed_.erase(it);
            continue;
        }
        it->second += base_dt_;
        if (it->second <= kDecontaminationSeconds || vehicle->speed != 0) {
            ++it;
            continue;
        }
        for (const auto id : vehicle->transports) {
            const auto* occupant = world_.mover(id);
            if (!occupant || occupant->vehicle != vehicle->id) continue;
            persons_.contaminate(id, kContamAtomic | kContamChemical | kContamBiological, false);
            Action leave;
            leave.type = Action::Type::LeaveVehicle;
            push_action(id, leave, ActionInsert::NewList);
        }
        it = decontamination_elapsed_.erase(it);
    }
}

void Simulation::write_contamination(Snapshot& out) const {
    out.contaminated.clear();
    for (const PersonState& p : persons_.all()) {
        if (p.contamination) {
            out.contaminated.push_back({p.id, p.contamination});
        }
    }
    std::ranges::sort(out.contaminated, {}, &ContaminationState::id);
    out.decontaminating.clear();
    for (const auto& [vehicle, elapsed] : decontamination_elapsed_) {
        if (is_decontaminating(vehicle)) {
            out.decontaminating.push_back(
                {vehicle, std::clamp(1.0f - elapsed / kDecontaminationSeconds, 0.0f, 1.0f)});
        }
    }
    std::ranges::sort(out.decontaminating, {}, &DecontaminationState::vehicle);
}

} // namespace oe::sim
