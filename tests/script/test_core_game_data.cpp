// Optional integration exercise with the separately distributed OpenEmery Core test mod.
#include "freeplay_harness.hpp"
#include "oe/sim/vec.hpp"

using namespace freeplay_test;

TEST_CASE("OECore: freeplay vehicle and crew") {
    const char* mod = std::getenv("OE_CORE_MOD");
    if (!mod || !std::getenv("OE_GAME_DIR")) {
        MESSAGE("skipped, set OE_GAME_DIR and OE_CORE_MOD to the prepared mod's absolute path");
        return;
    }
    FreePlay game;
    REQUIRE(game.start(mod));
    game.run(1);
    auto& sim = *game.sim;
    const auto& world = sim.world();
    const auto engine = world.find_by_name("OECoreEngine");
    const auto first = world.find_by_name("OECoreEngine_1");
    const auto second = world.find_by_name("OECoreEngine_2");
    REQUIRE(engine != kNoObject);
    REQUIRE(first != kNoObject);
    REQUIRE(second != kNoObject);
    REQUIRE(world.mover(engine));
    const auto home = game.position(engine);
    const auto owner = DataOwner::of(engine);
    Vec3 site = home;
    for (const auto& point : sim.roads().nodes()) {
        const float distance = distance_xy(point, home);
        if (distance > 3500 && distance < 6000) {
            site = point;
            break;
        }
    }
    REQUIRE(distance_xy(home, site) > 3500);
    { // Parking ends the alarmed shift.
        REQUIRE(world.mover(engine)->passengers.size() == 2);
        REQUIRE(game.order("OECoreHazard", engine, engine));
        CHECK(world.lights(engine).blinker == 3);
        REQUIRE(game.order("OECoreHazard", engine, engine));
        REQUIRE(game.order("OECoreSceneLights", engine, engine));
        CHECK(world.lights(engine).special);
        REQUIRE(game.order("OECoreSceneLights", engine, engine));
        REQUIRE(game.order("OECoreBlueLights", engine, engine));
        CHECK(world.lights(engine).blue);
        REQUIRE(game.order("OECoreSiren", engine, engine));
        CHECK(world.mover(engine)->response == Response::LightsAndSiren);
        std::int32_t sample = 0;
        REQUIRE(world.data().get_int(owner, "core.siren", sample));
        CHECK(sim.sound_playing(static_cast<std::uint32_t>(sample)));
        REQUIRE(game.order_ground("OECoreDrive", engine, site));
        game.run(4);
        REQUIRE(distance_xy(game.position(engine), home) > 1000);
        CHECK_FALSE(sim.sound_playing(static_cast<std::uint32_t>(sample)));
        CHECK_FALSE(world.data().has(owner, "core.siren"));
        CHECK(world.timers().size(engine) == 0);

        REQUIRE(game.order("OECoreDrill", engine, engine));
        const auto target = world.find_by_name("OECoreTarget");
        REQUIRE(target != kNoObject);
        REQUIRE(sim.fire().is_smoking(target));
        REQUIRE(game.order("OECoreDismount", engine, engine, {first, second}));
        REQUIRE(world.mover(engine)->passengers.empty());
        REQUIRE(game.order("OECoreEquipGetExtinguisher", first, engine));
        game.run(6);
        REQUIRE(sim.equipment(first) == model::kEquipFireExtinguisher);
        REQUIRE(game.order("OECoreUseExtinguisher", first, target));
        game.run(11);
        CHECK_FALSE(sim.fire().is_smoking(target));
        REQUIRE(game.order("OECoreReturnEquipment", first, first));
        CHECK(sim.equipment(first) == 0);
        std::int32_t stock = 0;
        REQUIRE(world.data().get_int(owner, "core.equip.stock.extinguisher", stock));
        CHECK(stock == 2);
        REQUIRE(game.order("OECoreMount", engine, engine, {first, second}));
        REQUIRE(world.mover(engine)->passengers.size() == 2);
        REQUIRE(game.order("OECoreReturn", engine, engine));
        CHECK(distance_xy(home, game.position(engine)) <= 500);
        CHECK_FALSE(world.data().has(owner, "core.vehicle.busy"));
        CHECK_FALSE(world.lights(engine).blue);
        CHECK(world.timers().size(first) == 0);
        CHECK(world.timers().size(engine) == 0);
    }
    game.report();
    CHECK(game.errors.empty());
}
