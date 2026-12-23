#include "rescue_mission.hpp"
#include "oe/sim/vec.hpp"

using namespace oe;
using test_campaign::Scene;

TEST_CASE("dispatch: the water bomber flies to the player's fire, drops once and leaves" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m11.e4m", [](Scene& scene) {
        auto& s = scene.s;
        const auto& world = scene.world;
        const auto before = s.money();
        net::CallUnit call;
        call.unit = "LF";
        scene.client.send(call);
        scene.step();
        CHECK(s.money() == before);
        sim::FireId fire{};
        s.fire().for_each_burning([&](sim::FireId id, sim::ObjectId, Vec3 point) {
            if (!fire) {
                fire = id;
                call.target = point;
            }
        });
        REQUIRE(fire);
        call.to_target = true;
        const auto plane = world.next_id();
        scene.client.send(call);
        scene.step();
        REQUIRE(world.mover(plane));
        CHECK(s.money() == before - 5000);
        CHECK(world.mover(plane)->params.mover_class == sim::MoverClass::Airplane);
        const auto start = scene.at(plane);
        REQUIRE(sim::distance_xy(start, call.target) > 500);
        int drops = 0;
        Vec3 last = start;
        for (int tick = 0; tick < 2400 && world.exists(plane); ++tick) {
            last = scene.at(plane);
            s.tick();
            for (const auto& event : s.events()) {
                const auto* drop = std::get_if<sim::event::AirDrop>(&event);
                if (!drop) continue;
                ++drops;
                CHECK(sim::distance_xy(drop->position, call.target) < 1);
                CHECK(sim::distance_xy(last, call.target) < 50);
                CHECK(last.z > s.ground_height(last.x, last.y) + 500);
                const auto f = s.fire().fire(fire);
                CHECK((!f || !f->burning));
            }
        }
        CHECK(drops == 1);
        CHECK_FALSE(world.exists(plane));
        CHECK(sim::distance_xy(last, call.target) > 500);
    });
}

TEST_CASE("dispatch: fireboat arrives by water and sails back to base" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m12.e4m", [](Scene& scene) {
        const auto ship = scene.world.next_id();
        net::CallUnit call;
        call.unit = "FLB";
        scene.client.send(call);
        scene.step();
        REQUIRE(scene.world.mover(ship));
        const auto start = scene.at(ship);
        CAPTURE(start.x);
        CAPTURE(start.y);
        CAPTURE(start.z);
        CHECK(scene.world.mover(ship)->params.mover_class == sim::MoverClass::Ship);
        REQUIRE(scene.until([&] { return scene.world.mover(ship)->actions.empty(); }, 1200));
        const auto stop = scene.at(ship);
        CAPTURE(stop.x);
        CAPTURE(stop.y);
        CAPTURE(stop.z);
        CHECK(sim::distance_xy(start, stop) > 100);
        CHECK(scene.s.inside_water(ship));
        use_switches(scene, {"switch1", "switch2", "switch3", "switch oil"});
        REQUIRE(scene.until([&] { return !scene.s.is_mission_timer_started("treburn"); }, 240));
        REQUIRE(scene.until([&] { return !scene.s.mission_status().cutscene; }, 240));
        sim::ObjectId target;
        float nearest = 1e9f;
        scene.s.fire().for_each_burning([&](sim::FireId, sim::ObjectId owner, Vec3 point) {
            const float distance = sim::distance_xy(stop, point);
            if (distance < nearest && scene.world.exists(owner)) {
                target = owner;
                nearest = distance;
            }
        });
        REQUIRE(target);
        CAPTURE(nearest);
        order(scene, ship, "Extinguish", target);
        REQUIRE_FALSE(scene.world.mover(ship)->actions.empty());
        const bool out = scene.until([&] { return !scene.s.fire().is_burning(target); }, 1200);
        const auto at = scene.at(ship);
        CAPTURE(at.x);
        CAPTURE(at.y);
        CAPTURE(scene.at(target).x);
        CAPTURE(scene.at(target).y);
        CAPTURE(scene.world.mover(ship)->actions.size());
        REQUIRE(out);
        CHECK(sim::distance_xy(at, stop) > 500);
        CHECK(sim::distance_xy(at, scene.at(target)) <= scene.s.fire().params().cannon_range);
        CHECK(scene.s.inside_water(ship));
        order(scene, ship, "GoHome", ship);
        REQUIRE(scene.until([&] { return !scene.world.exists(ship); }, 1600));
    });
}

TEST_CASE("dispatch: the rescue trailer launches and retrieves its boat at the flood" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m08.e4m", [](Scene& scene) {
        const auto& world = scene.world;
        // A flooded road separates both launch ramps from the entry lane.
        // Set up the bridge first, then drive the trailer from its normal entry.
        REQUIRE(scene.s.bridge_points().size() == 1);
        const auto& site = scene.s.bridge_points().front();
        const auto bridge = world.next_id();
        net::CallUnit layer;
        layer.unit = "FGRB";
        layer.service = 3;
        scene.client.send(layer);
        scene.step();
        REQUIRE(world.mover(bridge));
        REQUIRE(scene.until([&] { return world.mover(bridge)->actions.empty(); }, 600));
        net::Click build{};
        build.position = site.centre;
        scene.client.send(net::Order{{bridge}, "Install", build});
        scene.step();
        REQUIRE(scene.until([&] { return world.mover(bridge)->actions.empty(); }, 800));
        CAPTURE(scene.at(bridge).x);
        CAPTURE(scene.at(bridge).y);
        REQUIRE(scene.s.bridge_layer_empty(bridge));
        order(scene, bridge, "GoHome", bridge);
        REQUIRE(scene.until([&] { return !world.exists(bridge); }, 800));
        const auto trailer = world.next_id();
        net::CallUnit call;
        call.unit = "TFMB";
        scene.client.send(call);
        scene.step();
        REQUIRE(world.mover(trailer));
        REQUIRE(world.mover(trailer)->carried_objects.size() == 1);
        const auto boat = world.mover(trailer)->carried_objects.front();
        REQUIRE(world.mover(boat));
        CHECK(world.mover(boat)->loaded_on == trailer);
        CHECK(world.mover(boat)->max_transports == 4);
        CHECK(world.mover(boat)->params.mover_class == sim::MoverClass::Boat);
        CHECK_FALSE(scene.s.selectable_by(sim::kHostPlayer, boat));
        // Send the launch command while the trailer is still driving onto the map.
        const auto entry = scene.at(trailer);
        CAPTURE(entry.x);
        CAPTURE(entry.y);
        net::Click click{};
        click.position = {2570, 2310, -530};
        scene.client.send(net::Order{{trailer}, "ShipDropWater", click});
        scene.step();
        REQUIRE_FALSE(world.mover(trailer)->actions.empty());
        scene.until([&] { return world.mover(trailer)->actions.empty(); }, 1200);
        const bool launched = !world.mover(boat)->loaded_on;
        const auto truck = scene.at(trailer);
        const auto hull = scene.at(boat);
        CAPTURE(truck.x);
        CAPTURE(truck.y);
        CAPTURE(hull.x);
        CAPTURE(hull.y);
        CAPTURE(hull.z);
        REQUIRE(launched);
        CHECK(scene.s.selectable_by(sim::kHostPlayer, boat));
        CHECK(scene.s.inside_water(boat));
        order(scene, trailer, "ShipUpWater", boat);
        REQUIRE(scene.until([&] { return world.mover(boat)->loaded_on == trailer; }, 400));
        CHECK_FALSE(scene.s.selectable_by(sim::kHostPlayer, boat));
    });
}
