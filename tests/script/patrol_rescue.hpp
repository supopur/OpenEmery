#pragma once

#include "rescue_mission.hpp"

namespace oe::test_campaign {

// A free firefighter with conjured shears appears at every occupied wreck. With `use_orders`
// he gets the player's UseShears order, otherwise the equipment use is forced. Only for maps
// that have trapped people at this point of the scenario.
inline void force_release(Scene& scene, bool use_orders = false) {
    std::vector<sim::ObjectId> crashes;
    for (const auto& m : scene.world.movers()) {
        if (m.enclosed_person && !(scene.world.flags(m.slot) & sim::kHidden)) crashes.push_back(m.id);
    }
    REQUIRE_FALSE(crashes.empty());
    for (const auto id : crashes) {
        const auto ff = force_spawn(scene, "mod:Prototypes/Persons/Fire Department/firefightermask.e4p", id);
        scene.s.execute(sim::cmd::SetEquipment{ff, model::kEquipShears});
        if (use_orders) {
            CAPTURE(scene.world.name(scene.world.slot(id)));
            CAPTURE(scene.s.inside_water(id));
            CAPTURE(scene.at(id).z);
            CAPTURE(scene.s.ground_height(scene.at(id).x, scene.at(id).y));
            order(scene, ff, "UseShears", id);
            REQUIRE_FALSE(scene.world.mover(ff)->actions.empty());
        } else {
            scene.s.execute(sim::cmd::UseEquipment{ff, id, 0, {}, 6});
        }
    }
    for (const auto id : crashes) {
        CAPTURE(scene.world.name(scene.world.slot(id)));
        REQUIRE(scene.until([&] { return !scene.world.mover(id)->enclosed_person; }, use_orders ? 400 : 180));
    }
}
} // namespace oe::test_campaign
