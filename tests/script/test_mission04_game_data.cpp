#include "player_patrol.hpp"

#include <cmath>

#include "oe/model/unit.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 04 stadium casualties with teleported units" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m04.e4m", [](test_campaign::Scene& scene) {
        auto& s = scene.s;
        REQUIRE(s.has_mission_objective("TRANSPORT_INJURED"));
        const auto& world = s.world();
        net::CallUnit engine;
        engine.unit = "RW";
        const auto rw = world.next_id();
        scene.client.send(engine);
        scene.step();
        REQUIRE(world.mover(rw));
        REQUIRE_FALSE(world.mover(rw)->passengers.empty());
        const auto firefighter = world.mover(rw)->passengers.front();
        scene.teleport(rw, {0, 0, s.ground_height(0, 0)});
        order(scene, rw, "EmptyCar", rw);
        REQUIRE(scene.until([&] { return !world.mover(firefighter)->vehicle; }, 150));
        scene.teleport(firefighter, scene.at(rw));
        order(scene, firefighter, "GetShears", rw);
        REQUIRE(scene.until([&] { return s.equipment(firefighter) == model::kEquipShears; }, 250));
        for (const auto* name : {"truck1", "truck2"}) {
            CAPTURE(name);
            const auto truck = world.find_by_name(name);
            REQUIRE(world.mover(truck));
            const auto racer = world.mover(truck)->enclosed_person;
            REQUIRE(racer);
            scene.teleport(firefighter, scene.at(truck));
            order(scene, firefighter, "UseShears", truck);
            REQUIRE(scene.until([&] { return !world.mover(truck)->enclosed_person; }, 350));
            CHECK(s.persons().find(racer)->injured);
        }
        const auto tire = world.find_by_name("tire1");
        REQUIRE(tire);
        REQUIRE(s.has_blocked_person(tire));
        net::CallUnit technical;
        technical.service = 3;
        technical.unit = "FGRR";
        const auto crane = world.next_id();
        scene.client.send(technical);
        scene.step();
        CAPTURE(s.money());
        REQUIRE(world.mover(crane));
        auto location = scene.at(tire);
        location.y += 700;
        scene.teleport(crane, location);
        order(scene, crane, "LiftWithCrane", tire);
        REQUIRE(scene.until([&] { return world.ladder(crane).busy; }, 20));
        CHECK(world.mover(crane)->carried_objects.empty());
        REQUIRE(scene.until([&] { return !world.mover(crane)->carried_objects.empty(); }, 1200));
        CHECK(world.ladder(crane).installed);
        net::Click drop{};
        drop.position = location;
        // Beside the crane where the load fits (the yard has fences and tyre stacks).
        for (int i = 1; i <= 32 && !s.crane_can_drop(crane, drop.position); ++i) {
            const float turn = static_cast<float>(i) * 0.3927f, out = i <= 16 ? 650.0f : 1000.0f;
            drop.position = {location.x + out * std::cos(turn), location.y + out * std::sin(turn), location.z};
        }
        REQUIRE(s.crane_can_drop(crane, drop.position));
        scene.client.send(net::Order{{crane}, "DropWithCrane", drop});
        scene.step();
        REQUIRE(scene.until([&] { return world.mover(crane)->carried_objects.empty(); }, 1200));
        CHECK(world.ladder(crane).installed);
        CHECK_FALSE(s.has_blocked_person(tire));

        // Treat all patients concurrently so the last casualty also gets a doctor in time.
        struct Rescue {
            sim::ObjectId patient, ambulance, doctor, team;
            Vec3 entry;
        };
        std::vector<Rescue> rescues;
        for (const auto& person : s.persons().all()) {
            if (person.injured && !person.dead && !(world.flags(world.slot(person.id)) & sim::kHidden)) {
                rescues.push_back({person.id, {}, {}, {}, {}});
            }
        }
        CAPTURE(rescues.size());
        REQUIRE(rescues.size() >= 3);
        for (auto& r : rescues) {
            CAPTURE(r.patient.value);
            r.ambulance = world.next_id();
            net::CallUnit call;
            call.service = 2;
            call.unit = "RTW";
            scene.client.send(call);
            scene.step();
            REQUIRE(world.mover(r.ambulance));
            const auto crew = world.mover(r.ambulance)->passengers;
            REQUIRE(crew.size() == 2);
            r.doctor = crew[0];
            r.team = crew[1];
            r.entry = scene.at(r.ambulance);
            auto park = scene.at(r.patient);
            park.x += 500;
            scene.teleport(r.ambulance, park);
            order(scene, r.ambulance, "EmptyCar", r.ambulance);
        }
        for (const auto& r : rescues) {
            REQUIRE(scene.until([&] { return world.mover(r.ambulance)->passengers.empty(); }, 150));
            auto approach = scene.at(r.patient);
            approach.y += 90;
            scene.teleport(r.doctor, approach);
            order(scene, r.doctor, "Heal", r.patient);
        }
        for (const auto& r : rescues) {
            CAPTURE(r.patient.value);
            REQUIRE(scene.until([&] { return s.persons().find(r.patient)->stable; }, 2400));
            scene.teleport(r.doctor, scene.at(r.ambulance));
            auto approach = scene.at(r.patient);
            approach.y += 90;
            scene.teleport(r.team, approach);
            order(scene, r.team, "Lift", r.patient);
        }
        for (const auto& r : rescues) {
            CAPTURE(r.patient.value);
            REQUIRE(scene.until([&] { return s.persons().find(r.patient)->carried_by == r.team; }, 300));
            auto parking = r.entry;
            parking.x = 0;
            parking.y = 0;
            parking.z = s.ground_height(0, 0);
            scene.teleport(r.ambulance, parking);
            scene.teleport(r.team, scene.at(r.ambulance));
            order(scene, r.team, "EnterCar", r.ambulance);
            REQUIRE(scene.until([&] { return !world.mover(r.ambulance)->transports.empty(); }, 300));
            scene.teleport(r.ambulance, r.entry);
            order(scene, r.ambulance, "GoHome", r.ambulance);
            REQUIRE(scene.until([&] { return !world.exists(r.patient); }, 900));
        }
        REQUIRE(scene.until([&] { return s.mission_status().result == sim::MissionResult::Succeeded; }, 60));
        CHECK(s.is_mission_objective_accomplished("TRANSPORT_INJURED"));
    });
}
