// Exercise the installed mod's own dispatch desk, crew scripts and automatic patrol.
#include "freeplay_harness.hpp"
#include "oe/sim/vec.hpp"

using namespace freeplay_test;

TEST_CASE("Winterberg: police board before patrol and dispatch" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_WINTERBERG_DIR"))) {
    FreePlay game;
    game.load_collision = true;
    REQUIRE(game.start(std::getenv("OE_WINTERBERG_DIR")));
    auto& sim = *game.sim;
    const auto& world = sim.world();
    game.run(8);

    ObjectId desk{};
    std::map<ObjectId, Vec3> cars;
    for (std::uint32_t slot = 0; slot < world.size(); ++slot) {
        const auto id = world.id(slot);
        if (has_command(sim, id, "rufe_pol")) desk = id;
        if (world.kind(slot) == ObjectKind::Vehicle && world.name(slot).starts_with("stw")) {
            cars.emplace(id, world.position(slot));
        }
    }
    REQUIRE(desk);
    REQUIRE(cars.size() >= 2);
    const Vec3 scene{2000, 1000, 0};
    const auto result = run_command(*game.host, sim, "rufe_pol", desk, kNoObject, scene);
    CAPTURE(result.refused);
    REQUIRE(result.ran);

    // One car responds to the click. Another leaves on the mod's timed patrol.
    std::set<ObjectId> staffed;
    bool arrived = false;
    for (int i = 0; i < 75 && (!arrived || staffed.size() < 2); ++i) {
        game.run(1);
        for (const auto& [id, start] : cars) {
            const auto* car = world.mover(id);
            if (!car || distance_xy(game.position(id), start) < 500) continue;
            REQUIRE(car->passengers.size() == 2);
            for (const auto person : car->passengers) {
                REQUIRE(world.mover(person));
                CHECK(world.mover(person)->vehicle == id);
            }
            staffed.insert(id);
            if (distance_xy(game.position(id), scene) < 200) arrived = true;
        }
    }
    CHECK(arrived);
    CHECK(staffed.size() >= 2);
    for (const auto& error : game.errors) MESSAGE(error);
    CHECK(game.errors.empty());
}
