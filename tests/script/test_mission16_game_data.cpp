#include "player_patrol.hpp"
#include "rescue_mission.hpp"

#include "oe/sim/vec.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 16 festival objectives with forced setup" *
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
        scene.teleport(rw, {0, 0, s.ground_height(0, 0)});
        order(scene, rw, "EmptyCar", rw);
        REQUIRE(scene.until([&] { return !world.mover(ff)->vehicle; }, 120));
        const auto pad = s.jumppad_target(pylon);
        REQUIRE(pad);
        scene.teleport(ff, scene.at(rw));
        order(scene, ff, "GetJumppad", rw);
        REQUIRE(scene.until([&] { return s.equipment(ff) == model::kEquipJumppad; }, 250));
        // Approach from beside the target so the scripted retreat has a direction.
        scene.teleport(ff, {pad->x + 100, pad->y, pad->z});
        order(scene, ff, "UseJumppad", pylon);
        REQUIRE(scene.until([&] {
            const auto& actions = world.mover(ff)->actions;
            return !actions.empty() && actions.front().type == sim::Action::Type::UseEquipment;
        }, 150));
        const auto man = world.find_by_name("pylonman");
        REQUIRE(world.mover(man));
        REQUIRE(world.mover(man)->house == pylon);
        REQUIRE(scene.until([&] { return s.house_jumppad(pylon) != nullptr; }, 120));
        const auto cushion = s.house_jumppad(pylon)->object;
        CHECK(s.house_jumppad(pylon)->state == sim::JumpPad::State::Installing);
        CHECK(s.equipment(ff) == 0);
        REQUIRE(scene.until([&] { return !world.mover(man)->house; }, 90));
        REQUIRE(scene.until([&] { return scene.at(man) == scene.at(cushion); }, 60));
        REQUIRE(s.jumppad(cushion));
        CHECK(s.jumppad(cushion)->state == sim::JumpPad::State::Installed);
        order(scene, ff, "PickUp", cushion);
        REQUIRE(scene.until([&] { return !world.exists(cushion); }, 240));
        CHECK(s.equipment(ff) == model::kEquipJumppad);
        CHECK_FALSE(s.house_jumppad(pylon));
        order(scene, ff, "RemoveEquipment", ff);
        REQUIRE(scene.until([&] { return !s.equipment(ff); }, 100));

        const std::uint32_t blocked = 1u << 31, pullable = 32, flotsam = 4096;
        CHECK((s.object_flags(drummer) & blocked) != 0);
        for (const auto section : sections) {
            CAPTURE(section.value);
            REQUIRE((s.object_flags(section) & flotsam) != 0);
            scene.teleport(ff, scene.at(rw));
            order(scene, ff, "GetShears", rw);
            REQUIRE(scene.until([&] { return s.equipment(ff) == model::kEquipShears; }, 250));
            scene.teleport(ff, scene.at(section));
            order(scene, ff, "M16UseShears", section);
            REQUIRE(scene.until([&] { return s.object_flags(section) & pullable; }, 260));
            CHECK((s.object_flags(section) & flotsam) == 0);
            scene.teleport(ff, scene.at(section));
            order(scene, ff, "RemoveEquipment", ff);
            REQUIRE(scene.until([&] { return !s.equipment(ff); }, 100));
            order(scene, ff, "Pull", section);
            REQUIRE(scene.until([&] { return world.mover(ff)->pulling == section; }, 160));
            // The drag is forced by moving the firefighter; the girder has to follow.
            const auto before = scene.at(section);
            auto away = before;
            away.x += 1000;
            s.execute(sim::cmd::SetPosition{ff, away});
            s.tick();
            CHECK(sim::distance_xy(scene.at(section), before) > 100);
            order(scene, ff, "StopPull", ff);
            REQUIRE(scene.until([&] { return !world.mover(ff)->pulling; }, 60));
        }
        CHECK((s.object_flags(drummer) & blocked) == 0);
        for (const auto rowdy : rowdies) player_escort(scene, rowdy);
        REQUIRE(s.has_mission_objective("M16_ROWDIES"));
        REQUIRE(scene.until([&] { return s.is_mission_objective_accomplished("M16_ROWDIES"); }, 40));
        force_extinguish(scene, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p");
        force_transport(scene, "RTW");
        victory(scene);
    });
}
