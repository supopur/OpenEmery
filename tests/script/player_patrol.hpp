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

} // namespace oe::test_campaign
