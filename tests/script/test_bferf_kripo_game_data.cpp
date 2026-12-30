// BFERF's Kripo car in free play: the mod keeps it hidden at its staging spot on the map's
// edge, the call reveals it 80 s later and drives it out. Needs OE_GAME_DIR and BFERF.
#include "freeplay_harness.hpp"

#include <string>

using namespace freeplay_test;

namespace {

constexpr const char* kMod = "BFERF v1.0.2";

std::string describe(const Simulation& sim, ObjectId id) {
    const World& w = sim.world();
    const std::uint32_t slot = w.slot(id);
    if (slot == World::kNoSlot) return "the vehicle is gone";
    const Vec3 at = w.position(slot);
    std::string out = "pos " + std::to_string(at.x) + " " + std::to_string(at.y) + " " + std::to_string(at.z) +
                      " flags " + std::to_string(w.flags(slot)) + " prototype " + std::string(w.prototype(slot));
    if (const Mover* m = w.mover(id)) {
        out += " heading " + std::to_string(m->heading) + " size " + std::to_string(m->params.length) + "x" +
               std::to_string(m->params.width) + " class " + std::to_string(static_cast<int>(m->params.mover_class)) +
               " speed " + std::to_string(m->params.max_speed) + " seats " + std::to_string(m->max_passengers) +
               " aboard " + std::to_string(m->passengers.size()) + " actions";
        for (const Action& a : m->actions) {
            out += " " + std::to_string(static_cast<int>(a.type)) + ":" + std::to_string(a.mode) + ":" + a.command;
        }
    }
    out += "\nplans:";
    for (const PathPlan& plan : sim.traced_plans()) {
        out += "\n plan " + std::to_string(plan.serial) + (plan.ok ? " ok" : " failed");
        for (const std::string& line : plan.log) out += "\n  " + line;
    }
    return out;
}

} // namespace

TEST_CASE("BFERF: the Kripo car drives out of its staging spot" * doctest::skip(!has_mod(kMod))) {
    FreePlay game;
    game.load_collision = true;
    REQUIRE(game.start(kMod));
    const ObjectId depot =
        game.spawn(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__Leitstand/BFE_ALL.e4p", "BFE_ALL", kNoObject, 0, 0);
    REQUIRE(run_command(*game.host, *game.sim, "VCmdStartInit", depot, depot, game.position(depot)).ran);
    game.run(90);

    ObjectId car;
    const World& w = game.sim->world();
    for (std::uint32_t s = 0; s < w.size(); ++s) {
        if (w.kind(s) == ObjectKind::Vehicle && w.name(s) == "PP_60_98") car = w.id(s);
    }
    REQUIRE(car);
    game.sim->trace_path(car);
    INFO("at the station: ", describe(*game.sim, car));

    // A point on a road some way off, inside the map.
    const Vec3 home = game.position(car);
    const auto road = [&](float near, float far) {
        for (const Vec3& node : game.sim->roads().nodes()) {
            const float d = distance_xy(node, home);
            if (d > near && d < far) return node;
        }
        return Vec3{};
    };
    const Vec3 first = road(4000, 7000);
    // The call's button is some other unit's in the mod; without one here, the car takes it.
    ObjectId caller;
    for (std::uint32_t slot = 0; slot < w.size() && !caller; ++slot) {
        if (has_command(*game.sim, w.id(slot), "Alarm_Kripo")) caller = w.id(slot);
    }
    if (!caller) {
        caller = car;
        game.sim->execute(cmd::AssignCommand{car, "Alarm_Kripo"});
    }
    const CommandRun call = run_command(*game.host, *game.sim, "Alarm_Kripo", caller, kNoObject, first);
    INFO("Alarm_Kripo refused: ", std::string(call.refused));
    REQUIRE(call.ran);
    game.run(140);
    INFO("after the call: ", describe(*game.sim, car));
    CHECK(distance_xy(game.position(car), home) > 1500);

    const Vec3 before = game.position(car);
    const Vec3 second = road(9000, 12000);
    game.sim->execute(cmd::MoveTo{car, second});
    game.run(30);
    INFO("after the order: ", describe(*game.sim, car));
    CHECK(distance_xy(game.position(car), before) > 500);
    game.report();
}
