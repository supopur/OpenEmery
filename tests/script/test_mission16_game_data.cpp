#include "rescue_mission.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 16 free the drummer and rescue the festival crowd" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m16.e4m", [](test_campaign::Scene& scene) {
        auto& s = scene.s;
        const auto& world = scene.world;
        const auto drummer = world.find_by_name("drummer");
        const auto pylon = world.find_by_name("virtualhouse");
        REQUIRE(drummer);
        REQUIRE(pylon);
        std::vector<sim::ObjectId> sections;
        std::vector<sim::ObjectId> rowdies;
        for (std::uint32_t slot = 0; slot < world.size(); ++slot) {
            if (world.name(slot) == "sliceable_object") sections.push_back(world.id(slot));
            if (world.name(slot) == "rowdy") rowdies.push_back(world.id(slot));
        }
        REQUIRE(sections.size() == 2);
        REQUIRE_FALSE(rowdies.empty());
        const auto rw = world.next_id();
        net::CallUnit engine;
        engine.unit = "RW";
        scene.client.send(engine);
        scene.step();
        REQUIRE(world.mover(rw));
        REQUIRE_FALSE(world.mover(rw)->passengers.empty());
        const auto ff = world.mover(rw)->passengers.front();
        s.execute(sim::cmd::LeaveVehicle{ff});
        REQUIRE(scene.until([&] { return !world.mover(ff)->vehicle; }, 120));
        scene.place(ff, scene.at(pylon));
        s.execute(sim::cmd::SetEquipment{ff, model::kEquipJumppad});
        s.execute(sim::cmd::UseEquipment{ff, pylon, 0, {}, 3});
        for (int i = 0; i < 80; ++i) s.tick();

        const std::uint32_t blocked = 1u << 31, pullable = 32, flotsam = 4096;
        CHECK((s.object_flags(drummer) & blocked) != 0);
        for (const auto section : sections) {
            CAPTURE(section.value);
            REQUIRE((s.object_flags(section) & flotsam) != 0);
            scene.place(ff, scene.at(section));
            s.execute(sim::cmd::SetEquipment{ff, model::kEquipShears});
            net::Click click{};
            click.target = section;
            click.position = scene.at(section);
            scene.client.send(net::Order{{ff}, "M16UseShears", click});
            scene.step();
            REQUIRE(scene.until([&] { return s.object_flags(section) & pullable; }, 260));
            CHECK((s.object_flags(section) & flotsam) == 0);
            scene.place(ff, scene.at(section));
            s.execute(sim::cmd::SetEquipment{ff, 0});
            sim::cmd::PushOrder pull;
            pull.object = ff;
            pull.kind = sim::OrderKind::Pull;
            pull.target = section;
            s.execute(pull);
            REQUIRE(scene.until([&] { return world.mover(ff)->pulling == section; }, 40));
            auto away = scene.at(section);
            away.x += 500;
            s.execute(sim::cmd::SetPosition{ff, away});
            s.tick();
            pull.kind = sim::OrderKind::StopPull;
            s.execute(pull);
            s.tick();
        }
        CHECK((s.object_flags(drummer) & blocked) == 0);
        scene.escort(rowdies);
        REQUIRE(s.has_mission_objective("M16_ROWDIES"));
        REQUIRE(scene.until([&] { return s.is_mission_objective_accomplished("M16_ROWDIES"); }, 40));
        suppress(scene, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p");
        transport(scene, "RTW");
        victory(scene);
    });
}
