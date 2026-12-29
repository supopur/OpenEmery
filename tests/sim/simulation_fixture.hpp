#pragma once

#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

namespace oe::sim::test {

inline model::MapObject placed(model::MapObjectKind kind, std::uint32_t id, Vec3 position, float heading = 0) {
    model::MapObject o;
    o.kind = kind;
    o.id = id;
    o.position = position;
    o.rotation = rotation_z(heading);
    o.bounds = {position - Vec3{120, 55, 0}, position + Vec3{120, 55, 150}};
    return o;
}

inline Vec3 position_of(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

template <class E> std::size_t count_events(const Simulation& sim) {
    std::size_t n = 0;
    for (const auto& e : sim.events()) {
        n += std::holds_alternative<E>(e);
    }
    return n;
}

// Ticks until `id` has no actions left, at most `seconds`; returns whether it got there.
inline bool run_until_idle(Simulation& sim, ObjectId id, float seconds) {
    const auto ticks = static_cast<int>(seconds / sim.dt());
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        if (sim.world().mover(id)->actions.empty()) {
            return true;
        }
    }
    return false;
}

inline const event::ActionFinished* last_finished(const Simulation& sim) {
    for (auto it = sim.events().rbegin(); it != sim.events().rend(); ++it) {
        if (const auto* f = std::get_if<event::ActionFinished>(&*it)) {
            return f;
        }
    }
    return nullptr;
}

} // namespace oe::sim::test
