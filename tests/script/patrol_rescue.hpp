#pragma once

#include "rescue_mission.hpp"

namespace oe::test_campaign {

inline void release_patients(Scene& scene) {
    std::vector<sim::ObjectId> crashes;
    for (const auto& m : scene.world.movers()) {
        if (m.enclosed_person && !(scene.world.flags(m.slot) & sim::kHidden)) crashes.push_back(m.id);
    }
    for (const auto id : crashes) {
        const auto ff = responder(scene, "mod:Prototypes/Persons/Fire Department/firefightermask.e4p", id);
        scene.s.execute(sim::cmd::SetEquipment{ff, model::kEquipShears});
        scene.s.execute(sim::cmd::UseEquipment{ff, id, 0, {}, 6});
    }
    for (const auto id : crashes) {
        REQUIRE(scene.until([&] { return !scene.world.mover(id)->enclosed_person; }, 180));
    }
}
} // namespace oe::test_campaign
