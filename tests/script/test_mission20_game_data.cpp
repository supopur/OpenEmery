#include "patrol_rescue.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 20 earthquake and flood objectives with forced setup" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m20.e4m", [](test_campaign::Scene& scene) {
        auto& s = scene.s;
        const auto& world = scene.world;
        scene.exit = Vec3{-13840, -9999, s.ground_height(-13840, -9999)};
        for (const auto* name : {"personA", "personB"}) {
            const auto person = world.find_by_name(name);
            REQUIRE(world.mover(person));
            const auto rescuer = force_spawn(scene, "mod:Prototypes/Persons/Fire Department/firefighternorm.e4p", person);
            const auto house = world.mover(person)->house;
            REQUIRE(house);
            const auto truck = world.next_id();
            auto at = scene.at(person);
            at.y -= 900;
            at.z = s.ground_height(at.x, at.y);
            s.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "mod:Prototypes/Vehicles/Fire Department/dlk.e4p",
                                      "", at, 0, sim::kHostPlayer});
            REQUIRE(world.mover(truck));
            s.execute(sim::cmd::PushLadder{truck, sim::LadderOp::Install, house, {}});
            REQUIRE(scene.until([&] { return world.ladder(truck).installed; }, 140));
            scene.teleport(rescuer, s.basket_position(truck));
            s.execute(sim::cmd::PushLadder{rescuer, sim::LadderOp::EnterBasket, truck, {}});
            REQUIRE(scene.until([&] { return world.ladder(truck).basket_person == rescuer; }, 100));
            order(scene, truck, "BasketUp", truck);
            REQUIRE(scene.until([&] { return world.ladder(truck).basket_up; }, 180));
            order(scene, rescuer, "DriveAwayPerson", person);
            REQUIRE(scene.until([&] { return world.mover(rescuer)->linked == person; }, 120));
            order(scene, truck, "BasketDown", truck);
            REQUIRE(scene.until([&] { return !world.ladder(truck).basket_up; }, 180));
            CHECK(world.mover(rescuer)->linked == person);
        }
        force_release(scene);
        force_air_drops(scene);
        force_transport(scene, "RTW");
        REQUIRE(scene.until([&] {
            return !s.script_presentation().player(sim::kHostPlayer).navigator.radar_texture.empty();
        }, 200));
        const auto& nav = s.script_presentation().player(sim::kHostPlayer).navigator;
        CHECK_FALSE(nav.interface_hidden);
        CHECK_FALSE(nav.notice.empty());
        CHECK(nav.notice == nav.mission_text);
        CHECK(nav.notice.find(R"(\n)") == std::string::npos);
        net::NavigatorReport report;
        report.answered_notice = nav.notice_id;
        report.accepted = true;
        scene.client.send(report);
        scene.step();
        CHECK(s.script_presentation().player(sim::kHostPlayer).navigator.notice.empty());
        REQUIRE(s.mission_status().result == sim::MissionResult::Running);
        for (int i = 1; i <= 2; ++i) {
            CAPTURE(i);
            const auto patient = world.find_by_name("p divearea" + std::to_string(i));
            REQUIRE(world.mover(patient));
            const auto diver = force_spawn(scene, "mod:Prototypes/Persons/Fire Department/diver.e4p", patient);
            for (std::size_t area = 0; area < s.num_virtual_objects(); ++area) {
                if (s.virtual_object_name(area) == "vo divearea" + std::to_string(i)) {
                    scene.teleport(diver, s.virtual_object_position(area));
                    break;
                }
            }
            REQUIRE(s.is_submergible(scene.at(diver)));
            net::Click click{};
            click.position = scene.at(diver);
            scene.client.send(net::Order{{diver}, "Dive", click, false});
            scene.step();
            REQUIRE(scene.until([&] { return s.persons().find(patient)->carried_by == diver; }, 240));
            scene.teleport(diver, *scene.exit);
            order(scene, diver, "UnloadPerson", diver);
            REQUIRE(scene.until([&] { return !s.persons().find(patient)->carried_by; }, 60));
        }
        force_air_drops(scene);
        force_transport(scene, "RTW");
        victory(scene);
    });
}
