#include "house_patrol.hpp"
#include "rescue_mission.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 06 informant objectives with forced setup" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m06.e4m", [](test_campaign::Scene& scene) {
        auto& s = scene.s;
        REQUIRE(s.has_mission_objective("M06_SAVE_INFORMANT"));
        const auto& world = s.world();
        const auto informant = world.find_by_name("informant");
        REQUIRE(world.mover(informant));
        const auto house = world.find_by_name("safehouse");
        REQUIRE(house);
        // The player needs time to dispatch units while the informant waits under cover.
        for (int tick = 0; tick < 600; ++tick) s.tick();
        REQUIRE_FALSE(s.persons().find(informant)->injured);
        // Secure both riflemen at once before leading the informant outside.
        std::vector<sim::ObjectId> snipers;
        for (std::uint32_t slot = 0; slot < world.size(); ++slot) {
            if (world.name(slot) == "terrorist_group_sniper") snipers.push_back(world.id(slot));
        }
        REQUIRE(snipers.size() == 2);
        for (const auto sniper : snipers) {
            const auto officer = force_spawn(scene, "mod:Prototypes/Persons/Police/policeman_m.e4p", sniper);
            order(scene, officer, "Arrest", sniper);
        }
        for (const auto sniper : snipers) {
            REQUIRE(scene.until([&] { return s.persons().find(sniper)->arrested; }, 250));
        }
        house_escort(scene, house, informant);
        // The attackers keep acting while the house is opened, with outcomes that are not pinned here.
        // Their other casualties and fires are forced away, so this does not show a clean escort.
        const auto injured = s.mission_counter("Injured Persons");
        const auto burning = s.mission_counter("Burning Objects");
        MESSAGE("after the escort: injured ", injured, ", burning objects ", burning);
        if (injured) force_transport(scene, "RTW");
        if (burning) force_extinguish(scene, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p");
        CAPTURE(s.mission_status().fail_reason);
        CAPTURE(s.mission_status().cutscene);
        victory(scene);
        CHECK(s.is_mission_objective_accomplished("M06_SAVE_INFORMANT"));
    });
}
