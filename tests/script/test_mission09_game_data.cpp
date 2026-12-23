#include "patrol_rescue.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 09 clear the blackout collisions and arrest the looters" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m09.e4m", [](test_campaign::Scene& scene) {
        auto& s = scene.s;
        const auto& world = scene.world;
        // The exit on this map is 6600 units away from the inbound road.
        scene.exit = Vec3{-5343, 11882, s.ground_height(-5343, 11882)};
        REQUIRE(s.has_mission_objective("M09_TRANSPORT_HACKER"));
        const auto hacker = world.find_by_name("hacker");
        REQUIRE(hacker);
        std::vector<sim::ObjectId> crashes;
        std::vector<sim::ObjectId> looters;
        for (std::uint32_t slot = 0; slot < world.size(); ++slot) {
            if (world.name(slot) == "accident" || world.name(slot) == "smoking truck")
                crashes.push_back(world.id(slot));
            if (world.name(slot) == "mobperson") looters.push_back(world.id(slot));
        }
        REQUIRE_FALSE(crashes.empty());
        REQUIRE_FALSE(looters.empty());
        REQUIRE(crashes.size() == 7);
        REQUIRE(looters.size() == 8);
        scene.escort({hacker});
        REQUIRE(s.is_mission_objective_accomplished("M09_TRANSPORT_HACKER"));
        release_patients(scene);
        water_drops(scene);
        for (const auto crash : crashes) {
            CAPTURE(crash.value);
            CAPTURE(world.name(world.slot(crash)));
            const auto truck = world.next_id();
            net::CallUnit call;
            call.service = 3;
            call.unit = "ASF";
            scene.client.send(call);
            scene.step();
            REQUIRE(world.mover(truck));
            CHECK((s.object_flags(crash) & 16u) != 0);
            scene.place(truck, scene.at(crash));
            sim::cmd::PushOrder load;
            load.object = truck;
            load.target = crash;
            load.kind = sim::OrderKind::LoadUp;
            s.execute(load);
            REQUIRE(scene.until([&] { return !world.mover(truck)->carried_objects.empty(); }, 120));
            scene.depart(truck);
            REQUIRE_FALSE(world.exists(crash));
        }
        REQUIRE(scene.until([&] { return s.is_mission_objective_accomplished("REMOVE_VEHICLES"); }, 60));
        transport(scene, "RTW");
        REQUIRE(scene.until([&] { return s.mission_status().cutscene; }, 60));
        REQUIRE(scene.until([&] { return !s.mission_status().cutscene; }, 800));
        if (s.mission_counter("Injured Persons")) transport(scene, "RTW");
        REQUIRE(scene.until([&] { return s.has_mission_objective("M09_TRANSPORT_MARAUDER"); }, 180));
        // The script counts arrests directly on its periodic crowd update.
        for (const auto looter : looters) {
            const auto cop = responder(scene, "mod:Prototypes/Persons/Police/policeman_m.e4p", looter);
            s.execute(sim::cmd::Arrest{cop, looter});
        }
        REQUIRE(scene.until([&] { return s.is_mission_objective_accomplished("M09_TRANSPORT_MARAUDER"); }, 180));
        for (const auto looter : looters) CHECK(s.persons().find(looter)->arrested);
        REQUIRE(scene.until([&] { return s.mission_status().cutscene; }, 80));
        REQUIRE(scene.until([&] { return !s.mission_status().cutscene; }, 500));
        suppress(scene, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p");
        victory(scene);
    });
}
