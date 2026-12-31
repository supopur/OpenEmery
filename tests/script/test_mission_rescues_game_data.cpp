#include "patrol_rescue.hpp"
#include "base_dive.hpp"

#include "oe/sim/vec.hpp"

using namespace oe;
using test_campaign::Scene;

TEST_CASE("campaign: Mission 11 airport rescue objectives with forced setup" *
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
        const auto cutter = force_spawn(scene, firefighter, wreck);
        s.execute(sim::cmd::SetEquipment{cutter, model::kEquipShears});
        order(scene, cutter, "UseShears", wreck);
        REQUIRE_FALSE(world.mover(cutter)->actions.empty());
        force_air_drops(scene);
        for (int i = 1; i <= 4; ++i) {
            CAPTURE(i);
            const auto debris = world.find_by_name("debris" + std::to_string(i));
            const auto patient = world.find_by_name("blocked" + std::to_string(i));
            REQUIRE(debris);
            REQUIRE(world.mover(patient));
            constexpr auto blocked = 1u << 31;
            REQUIRE((s.object_flags(patient) & blocked) != 0);
            const auto worker = force_spawn(scene, firefighter, debris);
            const auto room = world.mover(patient)->house;
            REQUIRE(room);
            if (const auto* unit = s.unit(room); unit && !unit->has_ground_entrance()) {
                const auto truck = world.next_id();
                auto at = scene.at(debris);
                at.y -= 900;
                at.z = s.ground_height(at.x, at.y);
                s.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle,
                                          "mod:Prototypes/Vehicles/Fire Department/dlk.e4p",
                                          "", at, 0, sim::kHostPlayer});
                REQUIRE(world.mover(truck));
                s.execute(sim::cmd::PushLadder{truck, sim::LadderOp::Install, room, {}});
                REQUIRE(scene.until([&] { return world.ladder(truck).installed; }, 140));
                scene.teleport(worker, s.basket_position(truck));
                s.execute(sim::cmd::PushLadder{worker, sim::LadderOp::EnterBasket, truck, {}});
                REQUIRE(scene.until([&] { return world.ladder(truck).basket_person == worker; }, 100));
                order(scene, truck, "BasketUp", truck);
                REQUIRE(scene.until([&] { return world.ladder(truck).basket_up; }, 180));
                order(scene, worker, "EnterHouse", room);
            } else {
                if (unit && unit->entrance_door()) {
                    const auto entry = s.house_door_point(room, unit->entrance_door()->id, 60);
                    REQUIRE(entry);
                    scene.teleport(worker, *entry);
                }
                s.execute(sim::cmd::EnterHouse{worker, room});
            }
            REQUIRE(scene.until([&] { return world.mover(worker)->house == room; }, 120));
            auto stand = scene.at(debris);
            stand.x += world.radius_xy(world.slot(debris)) + 40;
            scene.teleport(worker, stand);
            order(scene, worker, "Pull", debris);
            INFO("flags " << s.object_flags(debris) << " actions " << world.mover(worker)->actions.size()
                  << " position " << scene.at(worker).x << ", " << scene.at(worker).y << " target "
                  << scene.at(debris).x << ", " << scene.at(debris).y);
            REQUIRE_FALSE(world.mover(worker)->actions.empty());
            REQUIRE(scene.until([&] { return world.mover(worker)->pulling == debris; }, 350));
            CHECK((s.object_flags(patient) & blocked) == 0);
            // The drag is forced by moving the worker; the debris has to follow.
            const auto before = scene.at(debris);
            auto away = before;
            away.x += 1000;
            s.execute(sim::cmd::SetPosition{worker, away});
            s.tick();
            CHECK(sim::distance_xy(scene.at(debris), before) > 100);
            order(scene, worker, "StopPull", worker);
            REQUIRE(scene.until([&] { return !world.mover(worker)->pulling; }, 60));
        }
        REQUIRE(scene.until([&] { return !world.mover(pilot)->vehicle; }, 180));
        force_air_drops(scene);
        force_transport(scene, "RTW");
        victory(scene);
    });
}

TEST_CASE("campaign: Mission 12 oil rig objectives with forced setup" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m12.e4m", [](Scene& scene) {
        auto& s = scene.s;
        REQUIRE(s.is_mission_timer_started("treburn"));
        use_switches(scene, {"switch1", "switch2", "switch3", "switch oil"});
        REQUIRE(scene.until([&] { return !s.is_mission_timer_started("treburn"); }, 240));
        REQUIRE(scene.until([&] { return !s.mission_status().cutscene; }, 240));
        std::vector<sim::ObjectId> drowning;
        for (const auto& person : s.persons().all()) {
            if (person.drowning() && !(scene.world.flags(scene.world.slot(person.id)) & sim::kHidden))
                drowning.push_back(person.id);
        }
        REQUIRE_FALSE(drowning.empty());
        for (const auto victim : drowning) {
            const auto diver = force_spawn(scene, "mod:Prototypes/Persons/Fire Department/diver.e4p", victim);
            order(scene, diver, "Lift", victim);
            INFO("victim " << victim.value << " actions " << scene.world.mover(diver)->actions.size()
                  << " position " << scene.at(diver).x << ", " << scene.at(diver).y << ", " << scene.at(diver).z
                  << " target " << scene.at(victim).x << ", " << scene.at(victim).y << ", " << scene.at(victim).z);
            REQUIRE_FALSE(scene.world.mover(diver)->actions.empty());
            REQUIRE(scene.until([&] { return s.persons().find(victim)->carried_by == diver; }, 180));
            scene.teleport(diver, scene.at(scene.world.find_by_name("switch oil")));
            order(scene, diver, "UnloadPerson", diver);
            REQUIRE(scene.until([&] { return !s.persons().find(victim)->carried_by; }, 60));
        }
        force_transport(scene, "RHC");
        force_extinguish(scene, "mod:Prototypes/Vehicles/Fire Department/flb.e4p");
        victory(scene);
    });
}

TEST_CASE("campaign: Mission 08 flood rescue objectives with forced setup" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m08.e4m", [](Scene& scene) {
        auto& s = scene.s;
        const auto& world = scene.world;
        REQUIRE(s.has_mission_objective("M08_RESCUE_PERSONS"));
        const Vec3 staging{0, 0, s.ground_height(0, 0)};
        const auto vehicle = [&](const char* path) {
            const auto id = world.next_id();
            s.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, path, "", staging, 0, sim::kHostPlayer});
            REQUIRE(world.mover(id));
            return id;
        };
        const auto boat = vehicle("mod:Prototypes/Vehicles/Fire Department/fmb.e4p");
        const auto* stage = s.nearest_landing_stage(true, {2732, 2468, 0}, 100, false);
        REQUIRE(stage);
        const auto mooring = s.landing_point(*stage, 0.7f);
        const auto bank = s.landing_point(*stage, -0.7f);
        REQUIRE(mooring);
        REQUIRE(bank);
        for (int i = 1; i <= 6; ++i) {
            CAPTURE(i);
            const auto person = world.find_by_name("drowning" + std::to_string(i));
            REQUIRE(person);
            scene.teleport(boat, scene.at(person));
            order(scene, boat, "PickUp", person);
            INFO("Boat " << scene.at(boat).x << ", " << scene.at(boat).y << ", " << scene.at(boat).z
                 << " swimmer " << scene.at(person).x << ", " << scene.at(person).y << ", " << scene.at(person).z
                 << " heading " << world.mover(boat)->heading << " speed " << world.mover(boat)->speed
                 << " queue length " << world.mover(boat)->actions.size() << " action "
                 << (world.mover(boat)->actions.empty() ? -1 : static_cast<int>(world.mover(boat)->actions.front().type))
                 << " transports " << world.mover(boat)->transports.size() << "/" << world.mover(boat)->max_transports);
            REQUIRE(scene.until([&] { return world.mover(person)->vehicle == boat; }, 90));
            scene.teleport(boat, *mooring);
            net::Click click{};
            click.position = *bank;
            scene.client.send(net::Order{{boat}, "ShipAnchor", click});
            scene.step();
            REQUIRE_FALSE(world.mover(boat)->actions.empty());
            CHECK(world.mover(person)->params.mover_class == sim::MoverClass::Civilian);
            REQUIRE(scene.until([&] { return !world.mover(person)->vehicle; }, 60));
        }
        for (int i = 1; i <= 3; ++i) {
            CAPTURE(i);
            const auto person = world.find_by_name("p divearea" + std::to_string(i));
            REQUIRE(person);
            const auto diver = force_spawn(scene, "mod:Prototypes/Persons/Fire Department/diver.e4p", person);
            for (std::size_t n = 0; n < s.num_virtual_objects(); ++n) {
                if (s.virtual_object_name(n) == "vo divearea" + std::to_string(i))
                    scene.teleport(diver, s.virtual_object_position(n));
            }
            REQUIRE(s.is_submergible(scene.at(diver)));
            net::Click click{};
            click.position = scene.at(diver);
            scene.client.send(net::Order{{diver}, "Dive", click, false});
            scene.step();
            check_base_dive(scene, diver);
            REQUIRE((world.flags(world.slot(person)) & sim::kHidden) == 0);
            REQUIRE(scene.until([&] { return s.persons().find(person)->carried_by == diver; }, 120));
            scene.teleport(diver, staging);
            s.execute(sim::cmd::UnloadPerson{diver});
            REQUIRE(scene.until([&] { return !s.persons().find(person)->carried_by; }, 60));
        }
        const auto rescue = vehicle("mod:Prototypes/Vehicles/TEC/fgr_t.e4p");
        const auto engineer = force_spawn(scene, "mod:Prototypes/Persons/TEC/engineer.e4p", rescue);
        s.execute(sim::cmd::AddPassenger{rescue, engineer});
        REQUIRE(s.has_engineer_on_board(rescue));
        std::vector<sim::ObjectId> roofs;
        for (const auto& p : s.persons().all()) {
            if (world.name(world.slot(p.id)) == "onhouse") roofs.push_back(p.id);
        }
        REQUIRE_FALSE(roofs.empty());
        for (const auto person : roofs) {
            scene.teleport(rescue, scene.at(person));
            const auto* expected = s.persons().find(person)->injured ? "LiftWithRope" : "EvacuatePerson";
            const auto at = scene.at(person);
            INFO("roof casualty " << person.value << " " << expected << " z=" << at.z
                 << " ground=" << s.ground_height(at.x, at.y) << " water=" << s.inside_water(person)
                 << " house=" << world.mover(person)->house.value);
            order(scene, rescue, expected, person);
            REQUIRE_FALSE(world.mover(rescue)->actions.empty());
            REQUIRE(scene.until([&] { return world.mover(person)->vehicle == rescue; }, 240));
            // On the bank: a stretcher needs dry ground, and barrels explode in the flood.
            scene.teleport(rescue, *bank);
            // Landing is forced. The stretcher uses its own handover command.
            if (world.mover(rescue)->stretcher_patient == person) {
                order(scene, rescue, "UnfastenPerson", rescue);
                REQUIRE(scene.until([&] { return !world.mover(person)->vehicle; }, 60));
            } else {
                s.execute(sim::cmd::RemoveTransport{rescue, person});
                REQUIRE_FALSE(world.mover(person)->vehicle);
                scene.teleport(person, staging);
            }
        }
        force_transport(scene, "RTW");
        victory(scene);
    });
}

TEST_CASE("campaign: Mission 19 tunnel objectives with forced setup" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m19.e4m", [](Scene& scene) {
        auto& s = scene.s;
        scene.exit = Vec3{2308, -8264, s.ground_height(2308, -8264)};
        REQUIRE(s.has_mission_objective("M19_EVACUATE_CIVILS"));
        REQUIRE_FALSE(s.is_trigger_active("trigger_inside"));
        const auto people = s.trigger_objects("trigger_inside", 1u << static_cast<int>(sim::ObjectKind::Person));
        REQUIRE_FALSE(people.empty());
        net::CallUnit technical;
        technical.service = 3;
        technical.unit = "FGRI";
        const auto van = scene.world.next_id();
        scene.client.send(technical);
        scene.step();
        REQUIRE(scene.world.mover(van));
        REQUIRE_FALSE(scene.world.mover(van)->passengers.empty());
        const auto engineer = scene.world.mover(van)->passengers.front();
        const auto roof = scene.world.find_by_name("s2");
        REQUIRE(roof);
        REQUIRE(scene.world.find_command(scene.world.slot(van), "M19EnterTunnel"));
        scene.teleport(van, *scene.exit);
        order(scene, van, "M19EnterTunnel", roof);
        // Only the tunnel order's target is checked: the next teleport cancels the drive.
        REQUIRE_FALSE(scene.world.mover(van)->actions.empty());
        CHECK(s.is_in_trigger("trigger_enter", scene.world.mover(van)->actions.front().target));
        scene.teleport(van, *scene.exit);
        order(scene, van, "EmptyCar", van);
        REQUIRE(scene.until([&] { return !scene.world.mover(engineer)->vehicle; }, 120));
        const auto panel = scene.world.find_by_name("panel");
        REQUIRE(panel);
        scene.teleport(engineer, scene.at(panel));
        constexpr auto usable = 4u;
        REQUIRE((s.object_flags(panel) & usable) != 0);
        order(scene, engineer, "Use", panel);
        REQUIRE_FALSE(scene.world.mover(engineer)->actions.empty());
        // Forced evacuation: the civilians do not walk out.
        std::size_t evacuated = 0;
        for (const auto id : people) {
            const auto* p = s.persons().find(id);
            if (p && !p->injured && !p->dead && p->role == sim::PersonRole::Civilian) {
                scene.teleport(id, *scene.exit);
                ++evacuated;
            }
        }
        REQUIRE(evacuated > 0);
        force_release(scene);
        force_transport(scene, "RTW");
        force_extinguish(scene, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p");
        // The mission takes the flag off the panel once its use counted.
        REQUIRE(scene.until([&] { return !(s.object_flags(panel) & usable); }, 400));
        victory(scene);
    });
}
