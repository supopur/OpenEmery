// Police and carrying orders (Action::Type::Order, docs/sim.md "Police orders"). The original's
// numbers are unknown: every distance and time here is **likely**, picked to look right.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

namespace {

constexpr float kRedirectRadius = 500; // vehicles stopped around a policeman directing traffic
constexpr float kHaltHold = 0.5f;      // seconds a unit stays held; renewed every tick
constexpr float kNegotiateTime = 8;    // seconds of talking
constexpr float kAskTime = 3;          // seconds of questioning
constexpr float kEvacuateRadius = 800; // evacuating without a house: people this close to the unit
constexpr float kHoistReach = 600;     // a flying unit takes one person aboard from this far
constexpr float kPickUpReach = 600;    // an object is picked up from at most this far
constexpr float kDropGap = 80;         // objects are put down this far in front
constexpr float kRoadStep = 3000;      // RedirectCar: how far back along its way it drives

bool civilian(const PersonSystem& persons, ObjectId id) {
    const PersonState* p = persons.find(id);
    return p && p->role == PersonRole::Civilian && !p->injured && !p->dead && !p->carried_by;
}

} // namespace

bool Simulation::start_order(Mover& m, Action& a) {
    const auto kind = static_cast<OrderKind>(a.mode);
    const bool inside = m.vehicle || m.house;
    switch (kind) {
    case OrderKind::Halt:
    case OrderKind::Redirect:
    case OrderKind::SendPeople:
        return !inside && !m.vehicle_like();
    case OrderKind::RedirectCar: {
        if (!m.vehicle_like() || inside) {
            return false;
        }
        // It is let go and drives back the way it came.
        m.halted_time = 0;
        m.stopped_by_roadblock = false;
        const Vec3 pos = world_.position(m.slot);
        const Vec3 back = pos - Vec3{std::cos(m.heading), std::sin(m.heading), 0} * kRoadStep;
        return plan_move(m, back);
    }
    case OrderKind::Negotiate:
    case OrderKind::AskPerson:
        if (inside || !persons_.find(a.other)) {
            return false;
        }
        a.value = kind == OrderKind::Negotiate ? kNegotiateTime : kAskTime;
        return true;
    case OrderKind::Evacuate:
        return m.vehicle_like() && !m.vehicle && m.max_transports > 0;
    case OrderKind::EvacuatePerson:
        return m.vehicle_like() && !m.vehicle && m.max_transports > 0 && persons_.find(a.other);
    case OrderKind::Tag:
        return true;
    case OrderKind::PickUp: {
        const std::uint32_t ts = world_.slot(a.other);
        return !inside && ts != World::kNoSlot && a.other != m.id && !(world_.flags(ts) & kHidden) &&
               m.carried_objects.empty();
    }
    case OrderKind::Drop:
        return !m.carried_objects.empty();
    }
    return false;
}

void Simulation::order_step(Mover& m, Action& a) {
    const auto kind = static_cast<OrderKind>(a.mode);
    const Vec3 pos = world_.position(m.slot);
    switch (kind) {
    case OrderKind::Halt:
    case OrderKind::Redirect: {
        // Lasts until something clears it (the Stop command pushes a Tag with NEWLIST).
        const float radius = kind == OrderKind::Halt ? a.value : kRedirectRadius;
        const bool persons = kind == OrderKind::Halt && a.agent != 1;      // HALT_PERSONS, HALT_BOTH
        const bool vehicles = kind == OrderKind::Redirect || a.agent != 0; // HALT_VEHICLES, HALT_BOTH
        for (Mover& o : world_.movers()) {
            if (o.id == m.id || o.vehicle || (world_.flags(o.slot) & kHidden) ||
                distance_xy(world_.position(o.slot), pos) > radius) {
                continue;
            }
            if (o.vehicle_like()) {
                if (vehicles && world_.owner(o.slot) == kNoPlayer) {
                    o.halted_time = kHaltHold;
                    o.stopped_by_roadblock = true;
                }
            } else if (persons && civilian(persons_, o.id)) {
                o.halted_time = kHaltHold;
            }
        }
        break;
    }
    case OrderKind::RedirectCar:
        if (drive(m)) {
            finish_action(m, true);
        }
        break;
    case OrderKind::Negotiate:
    case OrderKind::AskPerson:
        a.value -= dt_;
        if (a.value <= 0) {
            finish_action(m, true);
        }
        break;
    case OrderKind::SendPeople: {
        std::vector<ObjectId> people;
        for (const Mover& o : world_.movers()) {
            if (!o.vehicle_like() && !o.vehicle && !o.house && o.id != m.id && civilian(persons_, o.id) &&
                distance_xy(world_.position(o.slot), a.target) <= a.value) {
                people.push_back(o.id);
            }
        }
        for (const ObjectId id : people) {
            Action flee;
            flee.type = Action::Type::Flee;
            flee.target = a.target;
            flee.value = a.value;
            push_action(id, flee, ActionInsert::NewList);
        }
        finish_action(m, true);
        break;
    }
    case OrderKind::Evacuate:
    case OrderKind::EvacuatePerson: {
        std::vector<ObjectId> people;
        if (kind == OrderKind::EvacuatePerson) {
            const Mover* t = world_.mover(a.other);
            if (t && !t->vehicle && persons_.find(a.other) &&
                distance_xy(world_.position(t->slot), pos) <= kHoistReach) {
                people.push_back(a.other);
            }
        } else {
            for (const Mover& o : world_.movers()) {
                if (o.vehicle_like() || o.vehicle || o.id == m.id) {
                    continue;
                }
                const PersonState* p = persons_.find(o.id);
                if (!p || p->role == PersonRole::Squad || p->role == PersonRole::Animal || p->dead) {
                    continue;
                }
                const bool wanted = a.other ? o.house == a.other
                                            : !o.house && distance_xy(world_.position(o.slot), pos) <= kEvacuateRadius;
                if (wanted) {
                    people.push_back(o.id);
                }
            }
        }
        bool all = !people.empty();
        for (const ObjectId id : people) {
            if (m.transports.size() >= m.max_transports) {
                all = false;
                break;
            }
            put_in_transport(m, id);
        }
        finish_action(m, all);
        break;
    }
    case OrderKind::Tag:
        events_.push_back(event::ActionTag{m.id, a.command});
        finish_action(m, true);
        break;
    case OrderKind::PickUp: {
        const std::uint32_t ts = world_.slot(a.other);
        if (ts == World::kNoSlot || distance_xy(world_.position(ts), pos) > kPickUpReach) {
            finish_action(m, false);
            break;
        }
        if (Mover* t = world_.mover(a.other)) {
            t->actions.clear();
            t->route.clear();
            t->next = 0;
            t->speed = 0;
        }
        world_.set_flags(ts, world_.flags(ts) | kHidden);
        m.carried_objects.push_back(a.other);
        finish_action(m, true);
        break;
    }
    case OrderKind::Drop: {
        const Vec3 dir{std::cos(m.heading), std::sin(m.heading), 0};
        Vec3 spot = pos + dir * kDropGap;
        for (const ObjectId id : m.carried_objects) {
            if (const std::uint32_t os = world_.slot(id); os != World::kNoSlot) {
                spot.z = ground_height(spot.x, spot.y);
                world_.set_position(os, spot);
                world_.set_flags(os, world_.flags(os) & ~kHidden);
            }
        }
        m.carried_objects.clear();
        finish_action(m, true);
        break;
    }
    }
}

} // namespace oe::sim
