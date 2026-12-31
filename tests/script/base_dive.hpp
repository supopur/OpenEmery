#pragma once

#include "patrol_mission.hpp"

#include <cmath>

namespace oe::test_campaign {

// Base Dive.script requests five seconds underwater. The separate diverdown
// and diverup clips in adult_anim each last 2999 ms and play at speed 1.
// Check each transition so a failed approach or an aborted action cannot
// pass merely by leaving the queue empty.
inline void check_base_dive(Scene& scene, sim::ObjectId diver) {
    auto& s = scene.s;
    const auto& world = scene.world;
    const auto phase = [&]() -> int {
        const auto* mover = world.mover(diver);
        if (!mover || mover->actions.empty()) return 0;
        const auto& a = mover->actions.front();
        if (a.type != sim::Action::Type::WaterAir || !a.started ||
            a.mode != static_cast<std::uint8_t>(sim::WaterAirKind::Dive)) return 0;
        return a.phase;
    };
    const auto check_phase = [&](int expected, const char* clip, float length) {
        CAPTURE(expected);
        REQUIRE(phase() == expected);
        CHECK(((world.flags(world.slot(diver)) & sim::kHidden) != 0) == (expected == sim::kDiveSubmerged));
        CHECK(s.animation_name(world.mover(diver)->actions.front().path) == clip);
        const auto start = s.time();
        REQUIRE(scene.until([&] { return phase() != expected; }, static_cast<int>(std::ceil(length / s.dt())) + 1));
        CHECK(std::abs(s.time() - start - length) <= s.dt() + 0.0001);
    };
    // These scenarios stage the diver on the site and issue a real scripted order.
    REQUIRE(scene.until([&] { return phase() != 0; }, 40));
    check_phase(sim::kDiveDescend, "diverdown", 2.999f);
    check_phase(sim::kDiveSubmerged, "", 5);
    check_phase(sim::kDiveSurface, "diverup", 2.999f);
    CHECK((world.flags(world.slot(diver)) & sim::kHidden) == 0);
}

} // namespace oe::test_campaign
