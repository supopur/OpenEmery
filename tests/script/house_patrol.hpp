#pragma once

#include "player_patrol.hpp"
#include "oe/model/unit.hpp"

namespace oe::test_campaign {

// Start outside, reveal the interior, then walk the prisoner back out through the door.
inline void house_escort(Scene& scene, sim::ObjectId house, sim::ObjectId suspect) {
    const auto& world = scene.world;
    const auto* building = scene.s.unit(house);
    REQUIRE(building);
    REQUIRE(building->entrance_door());
    const auto door = scene.s.house_door_point(house, building->entrance_door()->id, 60);
    REQUIRE(door);
    net::CallUnit call;
    call.service = 1;
    call.unit = "STW";
    const auto car = world.next_id();
    scene.client.send(call);
    scene.step();
    REQUIRE(world.mover(car));
    const auto entry = scene.at(car);
    REQUIRE_FALSE(world.mover(car)->passengers.empty());
    const auto officer = world.mover(car)->passengers.front();
    auto park = *door;
    park.x += 1200;
    park.z = scene.s.ground_height(park.x, park.y);
    scene.teleport(car, park);
    order(scene, car, "EmptyCar", car);
    REQUIRE(scene.until([&] { return world.mover(car)->passengers.empty(); }, 180));
    scene.teleport(officer, *door);
    order(scene, officer, "EnterHouse", house);
    REQUIRE(scene.until([&] { return world.mover(officer)->house == house; }, 250));
    CHECK((world.flags(world.slot(house)) & sim::kRoofOff) != 0);
    REQUIRE_FALSE(scene.s.persons().find(suspect)->injured);
    order(scene, officer, "Arrest", suspect);
    REQUIRE(scene.until([&] { return world.mover(officer)->linked == suspect; }, 300));
    REQUIRE_FALSE(scene.s.persons().find(suspect)->injured);
    CHECK(world.mover(suspect)->house == house);
    CHECK((world.flags(world.slot(suspect)) & sim::kInHouse) != 0);
    net::Click outside{};
    outside.position = outside.floor = park;
    scene.client.send(net::Order{{officer}, "MoveTo", outside});
    scene.step();
    REQUIRE(scene.until([&] { return !world.mover(officer)->house; }, 300));
    REQUIRE_FALSE(scene.s.persons().find(suspect)->injured);
    CHECK_FALSE(world.mover(suspect)->house);
    CHECK((world.flags(world.slot(suspect)) & sim::kInHouse) == 0);
    scene.teleport(officer, park);
    order(scene, officer, "PutInCar", car);
    REQUIRE(scene.until([&] { return world.mover(suspect)->vehicle == car; }, 300));
    REQUIRE_FALSE(scene.s.persons().find(suspect)->injured);
    scene.teleport(car, scene.exit.value_or(entry));
    order(scene, car, "GoHome", car);
    REQUIRE(scene.until([&] { return !world.exists(car); }, 900));
    REQUIRE_FALSE(world.exists(suspect));
}
} // namespace oe::test_campaign
