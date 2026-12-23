#include "player_patrol.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 05 station raid" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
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
        for (const auto dealer : dealers) {
            CAPTURE(world.name(world.slot(dealer)));
            player_escort(scene, dealer);
        }
        REQUIRE(scene.until([&] { return s.mission_status().result == sim::MissionResult::Succeeded; }, 400));
        CHECK(s.is_mission_objective_accomplished("M05_TRANSPORT_DEALER"));
        CHECK(s.all_mission_objectives_accomplished());
    });
}
