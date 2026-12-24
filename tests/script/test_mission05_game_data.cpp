#include "player_patrol.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 05 station raid with teleported units" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m05.e4m", [](test_campaign::Scene& scene) {
        auto& s = scene.s;
        REQUIRE(s.has_mission_objective("M05_TRANSPORT_DEALER"));
        const auto& world = s.world();
        std::vector<sim::ObjectId> dealers;
        for (const auto& person : s.persons().all()) {
            const auto& name = world.name(world.slot(person.id));
            if (name.starts_with("dealer") || name.starts_with("Dealer")) dealers.push_back(person.id);
        }
        REQUIRE(dealers.size() == 5);
        REQUIRE(s.is_mission_timer_started("t_areas"));
        const auto heli = world.next_id();
        net::CallUnit patrol;
        patrol.service = 1;
        patrol.unit = "PHC";
        scene.client.send(patrol);
        scene.step();
        REQUIRE(world.mover(heli));
        REQUIRE(scene.until([&] { return world.mover(heli)->airborne; }, 120));
        order(scene, heli, "SearchLightOn", heli);
        REQUIRE(world.lights(heli).searchlight);
        auto above = scene.at(dealers.front());
        above.z += 1500;
        scene.teleport(heli, above);
        order(scene, heli, "Follow", dealers.front());
        REQUIRE(scene.until([&] { return s.follow_target(heli) == dealers.front(); }, 40));
        REQUIRE(scene.until([&] { return !s.is_mission_timer_started("t_areas"); }, 40));
        for (const auto dealer : dealers) {
            CAPTURE(world.name(world.slot(dealer)));
            player_escort(scene, dealer);
        }
        REQUIRE(scene.until([&] { return s.mission_status().result == sim::MissionResult::Succeeded; }, 400));
        CHECK(s.is_mission_objective_accomplished("M05_TRANSPORT_DEALER"));
        CHECK(s.all_mission_objectives_accomplished());
    });
}
