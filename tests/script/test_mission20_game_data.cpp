#include "patrol_rescue.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 20 earthquake and flood" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m20.e4m", [](test_campaign::Scene& scene) {
        auto& s = scene.s;
        const auto& world = scene.world;
        scene.exit = Vec3{-13840, -9999, s.ground_height(-13840, -9999)};
        for (const auto* name : {"personA", "personB"}) {
            const auto person = world.find_by_name(name);
            REQUIRE(world.mover(person));
            const auto rescuer = responder(scene, "mod:Prototypes/Persons/Fire Department/firefighter.e4p", person);
            s.execute(sim::cmd::Arrest{rescuer, person, true});
            REQUIRE(scene.until([&] { return world.mover(rescuer)->linked == person; }, 120));
        }
        release_patients(scene);
        water_drops(scene);
        transport(scene, "RTW");
        REQUIRE(scene.until([&] { return s.script_presentation().player(sim::kHostPlayer).navigator.radar_texture != ""; }, 200));
        const auto& nav = s.script_presentation().player(sim::kHostPlayer).navigator;
        CHECK_FALSE(nav.interface_hidden);
        CHECK_FALSE(nav.notice.empty());
        CHECK(nav.notice == nav.mission_text);
        REQUIRE(s.mission_status().result == sim::MissionResult::Running);
        for (int i = 1; i <= 2; ++i) {
            CAPTURE(i);
            const auto patient = world.find_by_name("p divearea" + std::to_string(i));
            REQUIRE(world.mover(patient));
            const auto diver = responder(scene, "mod:Prototypes/Persons/Fire Department/diver.e4p", patient);
            for (std::size_t area = 0; area < s.num_virtual_objects(); ++area) {
                if (s.virtual_object_name(area) == "vo divearea" + std::to_string(i)) {
                    scene.place(diver, s.virtual_object_position(area));
                    break;
                }
            }
            REQUIRE(s.is_submergible(scene.at(diver)));
            s.execute(sim::cmd::WaterAirAction{diver, sim::WaterAirKind::Dive, {}, 1});
            REQUIRE(scene.until([&] { return s.persons().find(patient)->carried_by == diver; }, 240));
            scene.place(diver, *scene.exit);
            s.execute(sim::cmd::UnloadPerson{diver});
            REQUIRE(scene.until([&] { return !s.persons().find(patient)->carried_by; }, 60));
        }
        water_drops(scene);
        transport(scene, "RTW");
        victory(scene);
    });
}
