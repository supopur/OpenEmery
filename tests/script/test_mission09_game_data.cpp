#include "patrol_rescue.hpp"
#include "house_patrol.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 09 blackout objectives with forced setup" *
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
        REQUIRE(crashes.size() == 7);
        REQUIRE(looters.size() == 8);
        sim::ObjectId house;
        for (std::uint32_t slot = 0; slot < world.size(); ++slot) {
            if (world.kind(slot) == sim::ObjectKind::OpenHouse &&
                s.in_building(world.id(slot), scene.at(hacker), false)) house = world.id(slot);
        }
        REQUIRE(house);
        const auto* building = s.unit(house);
        REQUIRE(building);
        REQUIRE(building->entrance_door());
        const int door = building->entrance_door()->id;
        REQUIRE(world.house_state(house).doors.at(door).second);
        const auto front = s.house_door_point(house, door, 60);
        REQUIRE(front);
        const auto ff = force_spawn(scene, "mod:Prototypes/Persons/Fire Department/firefightermask.e4p", house);
        scene.teleport(ff, *front);
        s.execute(sim::cmd::SetEquipment{ff, model::kEquipFireAxe});
        order(scene, ff, "UseAxe", house);
        REQUIRE(scene.until([&] { return !world.house_state(house).doors.at(door).second; }, 260));
        scene.teleport(ff, scene.at(house));
        house_escort(scene, house, hacker);
        REQUIRE(s.is_mission_objective_accomplished("M09_TRANSPORT_HACKER"));
        force_release(scene);
        force_air_drops(scene);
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
            auto park = scene.at(crash);
            park.x += 700;
            scene.teleport(truck, park);
            order(scene, truck, "LoadUp", crash);
            REQUIRE(scene.until([&] { return !world.mover(truck)->carried_objects.empty(); }, 600));
            scene.teleport(truck, *scene.exit);
            order(scene, truck, "GoHome", truck);
            REQUIRE(scene.until([&] { return !world.exists(truck); }, 80));
            REQUIRE_FALSE(world.exists(crash));
        }
        REQUIRE(scene.until([&] { return s.is_mission_objective_accomplished("REMOVE_VEHICLES"); }, 60));
        force_transport(scene, "RTW");
        REQUIRE(scene.until([&] { return s.mission_status().cutscene; }, 60));
        REQUIRE(scene.until([&] { return !s.mission_status().cutscene; }, 800));
        // The script injures the people in the crashed lift when the cutscene is over.
        REQUIRE(scene.until([&] { return s.mission_counter("Injured Persons") > 0; }, 100));
        force_transport(scene, "RTW");
        REQUIRE(scene.until([&] { return s.has_mission_objective("M09_TRANSPORT_MARAUDER"); }, 180));
        // The script counts arrests directly on its periodic crowd update.
        for (const auto looter : looters) {
            const auto cop = force_spawn(scene, "mod:Prototypes/Persons/Police/policeman_m.e4p", looter);
            order(scene, cop, "Arrest", looter);
        }
        REQUIRE(scene.until([&] { return s.is_mission_objective_accomplished("M09_TRANSPORT_MARAUDER"); }, 180));
        for (const auto looter : looters) CHECK(s.persons().find(looter)->arrested);
        REQUIRE(scene.until([&] { return s.mission_status().cutscene; }, 80));
        REQUIRE(scene.until([&] { return !s.mission_status().cutscene; }, 500));
        force_extinguish(scene, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p");
        victory(scene);
    });
}
