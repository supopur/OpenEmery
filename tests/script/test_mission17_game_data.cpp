#include "rescue_mission.hpp"

#include "oe/model/unit.hpp"

using namespace oe;

TEST_CASE("campaign: Mission 17 laboratory objectives with forced setup" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m17.e4m", [](test_campaign::Scene& scene) {
        auto& s = scene.s;
        const auto& world = s.world();
        CHECK(s.money() == 25000);
        REQUIRE(s.mission_counter("Contaminated Persons") > 0);
        CHECK_FALSE(s.is_mission_objective_accomplished("M17_DECONTAMINATE"));
        REQUIRE(s.has_mission_objective("M17_SECURE_DOCUMENTS"));
        REQUIRE_FALSE(s.is_mission_objective_accomplished("M17_SECURE_DOCUMENTS"));
        sim::ObjectId aircraft;
        for (const auto& vehicle : world.movers()) {
            if (vehicle.vehicle_like() && s.vehicle_type(vehicle.id) == 400)
                aircraft = vehicle.id;
        }
        REQUIRE(aircraft);
        REQUIRE(world.mover(aircraft)->max_transports >= 10);
        const auto lab = world.find_by_name("lab");
        REQUIRE(lab);
        const auto engineer = force_spawn(scene, "mod:Prototypes/Persons/TEC/engineer.e4p", lab);
        const auto generator = world.find_by_name("generatorSwitch");
        const auto control = world.find_by_name("doorControl");
        REQUIRE(generator);
        REQUIRE(control);
        // The script lights the generator switch until its use counted and lights the door
        // control only once it has opened the laboratory.
        REQUIRE(world.lights(generator).special);
        REQUIRE_FALSE(world.lights(control).special);
        // Debris blocks the generator switch: the script makes it usable once that is gone.
        // Moving the debris is forced here.
        REQUIRE((s.object_flags(generator) & 4u) == 0); // OF_USABLE
        std::vector<sim::ObjectId> blockers;
        for (std::uint32_t slot = 0; slot < world.size(); ++slot) {
            if (world.name(slot) == "blockGenerator")
                blockers.push_back(world.id(slot));
        }
        REQUIRE_FALSE(blockers.empty());
        for (const auto blocker : blockers) {
            auto away = scene.at(generator);
            away.x += 20000;
            scene.teleport(blocker, away);
        }
        REQUIRE(scene.until([&] { return (s.object_flags(generator) & 4u) != 0; }, 100));
        for (const auto target : {generator, control}) {
            CAPTURE(world.name(world.slot(target)));
            scene.teleport(engineer, scene.at(target));
            order(scene, engineer, "Use", target);
            REQUIRE_FALSE(world.mover(engineer)->actions.empty());
            REQUIRE(scene.until([&] { return world.mover(engineer)->actions.empty(); }, 320));
        }
        REQUIRE_FALSE(world.lights(generator).special);
        REQUIRE(world.lights(control).special);
        CHECK((s.object_flags(lab) & 64u) != 0); // OF_ACCESSIBLE
        const auto door = s.door_point(lab, model::DoorUse::None, {}, true);
        REQUIRE(door);
        net::CallUnit call;
        call.service = 0;
        call.unit = "RW";
        const auto truck = world.next_id();
        scene.client.send(call);
        scene.step();
        REQUIRE(world.mover(truck));
        auto station = scene.at(truck);
        station.y -= 600;
        scene.teleport(truck, station);
        REQUIRE_FALSE(world.mover(truck)->passengers.empty());
        const auto crew = world.mover(truck)->passengers.front();
        s.execute(sim::cmd::ClearActions{truck});
        order(scene, truck, "EmptyCar", truck);
        REQUIRE(scene.until([&] { return !world.mover(crew)->vehicle; }, 120));
        s.execute(sim::cmd::SetPosition{crew, *door});
        order(scene, crew, "EnterHouse", lab);
        REQUIRE(scene.until([&] { return s.is_mission_objective_accomplished("M17_SECURE_DOCUMENTS"); }, 240));
        std::vector<sim::ObjectId> contaminated;
        for (const auto& person : s.persons().all()) {
            if (person.contamination) contaminated.push_back(person.id);
        }
        REQUIRE_FALSE(contaminated.empty());
        const auto dekon = world.next_id();
        call.unit = "DEKON";
        scene.client.send(call);
        scene.step();
        REQUIRE(world.mover(dekon));
        REQUIRE_FALSE(world.mover(dekon)->passengers.empty());
        const auto hazmat = world.mover(dekon)->passengers.front();
        auto staging = scene.at(dekon);
        staging.x += 1200;
        scene.teleport(dekon, staging);
        order(scene, dekon, "EmptyCar", dekon);
        REQUIRE(scene.until([&] { return !world.mover(hazmat)->vehicle; }, 120));
        for (const auto id : contaminated) {
            CAPTURE(id.value);
            auto entrant = id;
            if (s.persons().find(id)->injured) {
                scene.teleport(hazmat, scene.at(id));
                order(scene, hazmat, "Lift", id);
                REQUIRE(scene.until([&] { return s.persons().find(hazmat)->carrying == id; }, 300));
                entrant = hazmat;
            }
            scene.teleport(entrant, staging);
            if (entrant == hazmat) order(scene, hazmat, "EnterCar", dekon);
            else s.execute(sim::cmd::EnterVehicle{entrant, dekon});
            REQUIRE(scene.until([&] { return world.mover(id)->vehicle == dekon; }, 200));
            REQUIRE(scene.until([&] { return world.mover(dekon)->transports.empty(); }, 320));
            CHECK_FALSE(s.persons().find(id)->contamination);
            auto clean = staging;
            clean.y += 1200;
            scene.teleport(id, clean);
        }
        REQUIRE(scene.until([&] { return s.is_mission_objective_accomplished("M17_DECONTAMINATE"); }, 60));
        std::vector<sim::ObjectId> injured;
        for (const auto& p : s.persons().all()) {
            if (p.injured && !p.dead) injured.push_back(p.id);
        }
        REQUIRE_FALSE(injured.empty());
        // Shorten the journeys and bypass debris here. The aircraft is the one
        // placed on the map, so it must have space without a scripted seat change.
        for (const auto id : injured) {
            CAPTURE(id.value);
            CAPTURE(world.name(world.slot(id)));
            CAPTURE(world.flags(world.slot(id)));
            // Stage patients clear of wreckage before the final pickup.
            auto pickup = staging;
            pickup.x += 650;
            scene.teleport(id, pickup);
            scene.teleport(hazmat, pickup);
            order(scene, hazmat, "Lift", id);
            REQUIRE_FALSE(world.mover(hazmat)->actions.empty());
            REQUIRE(scene.until([&] { return s.persons().find(hazmat)->carrying == id; }, 300));
            const auto loading = s.door_point(aircraft, model::DoorUse::Person, staging);
            scene.teleport(hazmat, loading.value_or(scene.at(aircraft)));
            order(scene, hazmat, "PutInCar", aircraft);
            REQUIRE(scene.until([&] { return world.mover(id)->vehicle == aircraft; }, 200));
        }
        REQUIRE(scene.until([&] { return s.is_mission_objective_accomplished("M17_PLACE_INJURED"); }, 60));
        CHECK(s.mission_status().result == sim::MissionResult::Succeeded);
    });
}
