#pragma once

#include "patrol_mission.hpp"

namespace oe::test_campaign {

inline void order(Scene& scene, sim::ObjectId who, const char* command, sim::ObjectId target) {
    net::Click click{};
    click.target = target;
    click.position = scene.at(target);
    scene.client.send(net::Order{{who}, command, click, who == target});
    scene.step();
}

// Skip the journeys between work sites, using the player's commands at each site.
inline void player_escort(Scene& scene, sim::ObjectId suspect) {
    const auto& world = scene.world;
    REQUIRE(world.mover(suspect));
    net::CallUnit call;
    call.service = 1;
    call.unit = "STW";
    const auto car = world.next_id();
    scene.client.send(call);
    scene.step();
    REQUIRE(world.mover(car));
    const auto entry = scene.at(car);
    REQUIRE_FALSE(world.mover(car)->passengers.empty());
    const auto cop = world.mover(car)->passengers.front();
    auto park = scene.at(suspect);
    park.x += 350;
    scene.teleport(car, park);
    order(scene, car, "EmptyCar", car);
    REQUIRE(scene.until([&] { return world.mover(car)->passengers.empty(); }, 180));
    scene.teleport(cop, scene.at(suspect));
    order(scene, cop, "Arrest", suspect);
    REQUIRE(scene.until([&] { return world.mover(cop)->linked == suspect; }, 300));
    scene.teleport(cop, scene.at(car));
    order(scene, cop, "PutInCar", car);
    REQUIRE(scene.until([&] { return world.mover(suspect)->vehicle == car; }, 300));
    scene.teleport(car, scene.exit.value_or(entry));
    order(scene, car, "GoHome", car);
    REQUIRE(scene.until([&] { return !world.exists(car); }, 900));
    REQUIRE_FALSE(world.exists(suspect));
}

// The same orders for several suspects, with all officers working at the same time.
inline void player_escort_all(Scene& scene, const std::vector<sim::ObjectId>& suspects) {
    const auto& world = scene.world;
    struct Patrol {
        sim::ObjectId suspect, car, cop;
        Vec3 entry;
    };
    std::vector<Patrol> teams;
    for (const auto suspect : suspects) {
        REQUIRE(world.mover(suspect));
        net::CallUnit call;
        call.service = 1;
        call.unit = "STW";
        const auto car = world.next_id();
        scene.client.send(call);
        scene.step();
        REQUIRE(world.mover(car));
        REQUIRE_FALSE(world.mover(car)->passengers.empty());
        teams.push_back({suspect, car, world.mover(car)->passengers.front(), scene.at(car)});
        // Clear the shared entry before requesting another patrol. Otherwise
        // the server queues it until the first car has driven off the lane.
        // Stage outside the house trigger until all officers have dismounted.
        auto park = scene.at(suspect);
        park.x += 3200;
        const auto bay = scene.s.nearest_free_place(car, park, world.mover(car)->heading, 2000);
        REQUIRE(bay);
        scene.teleport(car, *bay);
    }
    for (const auto& t : teams) {
        order(scene, t.car, "EmptyCar", t.car);
    }
    for (const auto& t : teams) {
        REQUIRE(scene.until([&] { return world.mover(t.car)->passengers.empty(); }, 180));
    }
    for (const auto& t : teams) {
        // Match the room as well as the coordinates, so the follow order
        // does not send an officer back outside to approach the front door.
        const auto house = world.mover(t.suspect)->house;
        if (house)
            scene.s.execute(sim::cmd::SetPersonBehaviour{t.cop, sim::cmd::BehaviourSetting::EnteredHouse,
                                                         static_cast<float>(house.value), false, {}});
        scene.teleport(t.cop, scene.at(t.suspect));
        order(scene, t.cop, "Arrest", t.suspect);
    }
    for (const auto& t : teams) {
        CAPTURE(world.name(world.slot(t.suspect)));
        REQUIRE(scene.until([&] { return world.mover(t.cop)->linked == t.suspect; }, 300));
        const auto door = scene.s.door_point(t.car, model::DoorUse::Person, scene.at(t.cop));
        REQUIRE(door);
        scene.s.execute(sim::cmd::SetPersonBehaviour{t.cop, sim::cmd::BehaviourSetting::EnteredHouse,
                                                     0, false, {}});
        scene.teleport(t.cop, *door);
        order(scene, t.cop, "PutInCar", t.car);
    }
    for (const auto& t : teams) {
        CAPTURE(world.name(world.slot(t.suspect)));
        REQUIRE(scene.until([&] { return world.mover(t.suspect)->vehicle == t.car; }, 300));
        scene.teleport(t.car, scene.exit.value_or(t.entry));
        order(scene, t.car, "GoHome", t.car);
        REQUIRE(scene.until([&] { return !world.exists(t.car); }, 900));
        REQUIRE_FALSE(world.exists(t.suspect));
    }
}

} // namespace oe::test_campaign
