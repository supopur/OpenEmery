// Rosenburg (ROBMP) in free play, with the mod's own scripts: the tow truck a police officer calls
// takes away a wreck that a script made, as the mod's callouts do.
#include "freeplay_harness.hpp"

#include "oe/script/legacy_dispatch.hpp"

using namespace freeplay_test;

namespace {
constexpr const char* kMod = "ROBMP";
}

TEST_CASE("Rosenburg: the called tow truck takes a callout's wreck away" * doctest::skip(!has_mod(kMod))) {
    FreePlay game;
    game.load_collision = true;
    REQUIRE(game.start(kMod));
    game.run(3);
    const World& w = game.sim->world();
    const ObjectId staged = w.find_by_name("FCM_103_01_2"); // a wreck a callout copies
    REQUIRE(staged);
    const Vec3 at = game.position(staged);
    const ObjectId wreck = w.next_id();
    game.sim->execute(cmd::Spawn{ObjectKind::Vehicle, std::string(w.prototype(w.slot(staged))), "FOXCM_CALL_0_0", at,
                                 w.mover(staged)->heading, kNoPlayer});
    game.sim->execute(cmd::Remove{staged});
    game.run(2);
    const ObjectId cop =
        game.spawn(ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/POLm.e4p", "cop", wreck, 250, 0);
    REQUIRE(run_command(*game.host, *game.sim, "rufe_ASF", cop, wreck, at).ran);
    // Up to 110 s until it sets out, then the drive across the map.
    for (int s = 0; s < 400 && w.exists(wreck); s += 5) game.run(5);
    CHECK_FALSE(w.exists(wreck));
}
