#include "patrol_rescue.hpp"
#include "player_patrol.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 10 factory objectives with forced setup" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m10.e4m", [](test_campaign::Scene& scene) {
        auto& s = scene.s;
        const auto& world = scene.world;
        const auto owner = world.find_by_name("factory_owner");
        REQUIRE(s.has_mission_objective("M10_TRANSPORT_FACTORYOWNER"));
        REQUIRE(s.persons().find(owner));
        REQUIRE(s.persons().find(owner)->behaviour == 5);
        // The first attempt unmasks the suspect. He refuses and starts to flee.
        const auto cop = force_spawn(scene, "mod:Prototypes/Persons/Police/policeman_m.e4p", owner);
        order(scene, cop, "Arrest", owner);
        REQUIRE(scene.until([&] { return s.persons().find(owner)->behaviour == 3; }, 60));
        CHECK_FALSE(s.persons().find(owner)->arrested);
        player_escort(scene, owner);
        REQUIRE(scene.until([&] { return s.is_mission_objective_accomplished("M10_TRANSPORT_FACTORYOWNER"); }, 80));
        REQUIRE(s.has_mission_objective("M10_TRANSPORT_FACTORYOWNER"));
        force_release(scene);
        force_extinguish(scene, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p");
        force_transport(scene, "RTW");
        force_air_drops(scene);
        victory(scene);
    });
}
