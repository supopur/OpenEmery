#include "patrol_mission.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 03 an unseen patrol can wait out the countdown" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m03.e4m", [](test_campaign::Scene& scene) {
        auto& s = scene.s;
        REQUIRE(s.has_mission_objective("M03_PREPARE_ARREST"));
        REQUIRE_FALSE(s.has_mission_objective("M03_RETREAT"));
        // Keep the square clear and shorten only the four-minute wait.
        s.execute(sim::cmd::StartMissionCountdown{1});
        REQUIRE(scene.until([&] { return s.has_mission_objective("M03_ARREST_GANGSTERS"); }, 40));
        REQUIRE(s.mission_status().cutscene);
        REQUIRE(scene.until([&] { return !s.mission_status().cutscene; }, 1800));
        REQUIRE(s.mission_status().result == sim::MissionResult::Running);
        const auto& world = s.world();
        scene.escort({world.find_by_name("dealer1"), world.find_by_name("dealer2")});
        // The script injures the undercover officer during the exchange.
        const auto agent = world.find_by_name("vman");
        REQUIRE(s.persons().find(agent));
        REQUIRE(s.persons().find(agent)->injured);
        const auto ambulance = world.next_id();
        net::CallUnit call;
        call.service = 2;
        call.unit = "RTW";
        scene.client.send(call);
        scene.step();
        REQUIRE(world.mover(ambulance));
        const auto crew = world.mover(ambulance)->passengers;
        REQUIRE(crew.size() == 2);
        const auto entry = scene.at(ambulance);
        s.execute(sim::cmd::ClearActions{ambulance});
        s.execute(sim::cmd::SetPosition{ambulance, scene.at(agent)});
        scene.client.send(net::Order{{ambulance}, "EmptyCar", {}, true, 0});
        scene.step();
        REQUIRE(scene.until([&] { return world.mover(ambulance)->passengers.empty(); }, 150));
        s.execute(sim::cmd::SetPosition{crew[0], scene.at(agent)});
        s.execute(sim::cmd::Heal{crew[0], agent});
        REQUIRE(scene.until([&] { return s.persons().find(agent)->stable; }, 2400));
        s.execute(sim::cmd::SetPosition{crew[1], scene.at(agent)});
        s.execute(sim::cmd::Lift{crew[1], agent});
        REQUIRE(scene.until([&] { return s.persons().find(agent)->carried_by == crew[1]; }, 300));
        s.execute(sim::cmd::SetPosition{crew[1], scene.at(ambulance)});
        s.execute(sim::cmd::EnterVehicle{crew[1], ambulance});
        REQUIRE(scene.until([&] { return !world.mover(ambulance)->transports.empty(); }, 300));
        s.execute(sim::cmd::SetPosition{ambulance, entry});
        scene.depart(ambulance);
        REQUIRE(scene.until([&] { return !world.exists(agent); }, 900));
        REQUIRE(scene.until([&] { return s.mission_status().result == sim::MissionResult::Succeeded; }, 400));
        CHECK(s.is_mission_objective_accomplished("M03_ARREST_GANGSTERS"));
    });
}
