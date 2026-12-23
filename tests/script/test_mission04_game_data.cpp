#include "patrol_mission.hpp"

#include "oe/model/unit.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 04 rescue the stadium casualties" *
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
        s.execute(sim::cmd::LeaveVehicle{firefighter});
        REQUIRE(scene.until([&] { return !world.mover(firefighter)->vehicle; }, 150));
        s.execute(sim::cmd::SetEquipment{firefighter, model::kEquipShears});
        for (const auto* name : {"truck1", "truck2"}) {
            CAPTURE(name);
            const auto truck = world.find_by_name(name);
            REQUIRE(world.mover(truck));
            const auto racer = world.mover(truck)->enclosed_person;
            REQUIRE(racer);
            scene.place(firefighter, scene.at(truck));
            s.execute(sim::cmd::UseEquipment{firefighter, truck, 0, {}, 6});
            REQUIRE(scene.until([&] { return !world.mover(truck)->enclosed_person; }, 180));
            CHECK(s.persons().find(racer)->injured);
        }
        const auto tire = world.find_by_name("tire1");
        REQUIRE(tire);
        scene.place(firefighter, scene.at(tire));
        s.execute(sim::cmd::SetEquipment{firefighter, 0});
        sim::cmd::PushOrder pull;
        pull.object = firefighter;
        pull.kind = sim::OrderKind::Pull;
        pull.target = tire;
        s.execute(pull);
        REQUIRE(scene.until([&] { return world.mover(firefighter)->pulling == tire; }, 40));
        auto away = scene.at(tire);
        away.x += 500;
        s.execute(sim::cmd::SetPosition{firefighter, away});
        s.tick();
        pull.kind = sim::OrderKind::StopPull;
        s.execute(pull);
        s.tick();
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
            scene.place(r.ambulance, scene.at(r.patient));
            s.execute(sim::cmd::LeaveVehicle{r.doctor});
            s.execute(sim::cmd::LeaveVehicle{r.team});
        }
        for (const auto& r : rescues) {
            REQUIRE(scene.until([&] { return world.mover(r.ambulance)->passengers.empty(); }, 150));
            scene.place(r.doctor, scene.at(r.patient));
            s.execute(sim::cmd::Heal{r.doctor, r.patient});
        }
        for (const auto& r : rescues) {
            CAPTURE(r.patient.value);
            REQUIRE(scene.until([&] { return s.persons().find(r.patient)->stable; }, 2400));
            scene.place(r.team, scene.at(r.patient));
            s.execute(sim::cmd::Lift{r.team, r.patient});
        }
        for (const auto& r : rescues) {
            CAPTURE(r.patient.value);
            REQUIRE(scene.until([&] { return s.persons().find(r.patient)->carried_by == r.team; }, 300));
            auto parking = r.entry;
            parking.x = 0;
            parking.y = 0;
            parking.z = s.ground_height(0, 0);
            scene.place(r.ambulance, parking);
            scene.place(r.team, scene.at(r.ambulance));
            s.execute(sim::cmd::EnterVehicle{r.team, r.ambulance});
            REQUIRE(scene.until([&] { return !world.mover(r.ambulance)->transports.empty(); }, 300));
            scene.place(r.ambulance, r.entry);
            scene.depart(r.ambulance);
            REQUIRE(scene.until([&] { return !world.exists(r.patient); }, 900));
        }
        REQUIRE(scene.until([&] { return s.mission_status().result == sim::MissionResult::Succeeded; }, 60));
        CHECK(s.is_mission_objective_accomplished("TRANSPORT_INJURED"));
    });
}
