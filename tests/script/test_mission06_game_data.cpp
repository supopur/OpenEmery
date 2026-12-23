#include "player_patrol.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 06 escort the informant to base" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m06.e4m", [](test_campaign::Scene& scene) {
        auto& s = scene.s;
        REQUIRE(s.has_mission_objective("M06_SAVE_INFORMANT"));
        const auto& world = s.world();
        const auto informant = world.find_by_name("informant");
        REQUIRE(world.mover(informant));
        if (world.mover(informant)->house) {
            s.execute(sim::cmd::LeaveHouse{informant, {}});
            REQUIRE(scene.until([&] { return !world.mover(informant)->house; }, 300));
        }
        player_escort(scene, informant);
        REQUIRE(scene.until([&] { return s.mission_status().result == sim::MissionResult::Succeeded; }, 120));
        CHECK(s.is_mission_objective_accomplished("M06_SAVE_INFORMANT"));
    });
}
