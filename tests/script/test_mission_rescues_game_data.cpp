#include "rescue_mission.hpp"

using namespace oe;
using test_campaign::Scene;

TEST_CASE("campaign: Mission 11 rescue the pilot and clear airport debris" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m11.e4m", [](Scene& scene) {
        auto& s = scene.s;
        const auto& world = scene.world;
        REQUIRE(s.has_mission_objective("TRANSPORT_INJURED"));
        use_switches(scene, {"switch1", "switch2"});
        const auto pilot = world.find_by_name("jetpilot");
        REQUIRE(world.mover(pilot));
        const auto wreck = world.mover(pilot)->vehicle;
        REQUIRE(wreck);
        const auto firefighter = "mod:Prototypes/Persons/Fire Department/firefightermask.e4p";
        const auto cutter = responder(scene, firefighter, wreck);
        s.execute(sim::cmd::SetEquipment{cutter, model::kEquipShears});
        s.execute(sim::cmd::UseEquipment{cutter, wreck, 0, {}, 6});
        water_drops(scene);
        for (const auto* name : {"debris1", "debris2", "debris3", "debris4"}) {
            CAPTURE(name);
            const auto debris = world.find_by_name(name);
            REQUIRE(debris);
            sim::cmd::PushOrder pull;
            pull.object = responder(scene, firefighter, debris);
            pull.kind = sim::OrderKind::Pull;
            pull.target = debris;
            s.execute(pull);
            REQUIRE(scene.until([&] { return world.mover(pull.object)->pulling == debris; }, 40));
            auto away = scene.at(debris);
            away.x += 500;
            s.execute(sim::cmd::SetPosition{pull.object, away});
            s.tick();
            pull.kind = sim::OrderKind::StopPull;
            s.execute(pull);
            s.tick();
        }
        REQUIRE(scene.until([&] { return !world.mover(pilot)->vehicle; }, 180));
        water_drops(scene);
        transport(scene, "RTW");
        victory(scene);
    });
}
