// The look settings scripts hold (cmd::SetLook, docs/modding/look.md "Scripts").
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <variant>

using namespace oe;
using namespace oe::sim;

namespace {

void run(Simulation& sim, float seconds) {
    const int ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) sim.tick();
}

std::size_t rejections(Simulation& sim) {
    sim.tick();
    return static_cast<std::size_t>(std::count_if(sim.events().begin(), sim.events().end(), [](const Event& e) {
        return std::holds_alternative<event::CommandRejected>(e);
    }));
}

} // namespace

TEST_CASE("look override: comes in, changes and goes out over time") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::SetLook{"grade.saturation", 0.0f, 0, 0, 10.0f, false});
    REQUIRE(sim.look_overrides().size() == 1);
    run(sim, 5.0f);
    CHECK(sim.look_overrides()[0].weight_at(sim.time()) == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(sim.look_overrides()[0].value_at(sim.time())[0] == 0.0f);

    // A new value starts from where the setting is.
    sim.execute(cmd::SetLook{"grade.saturation", 2.0f, 0, 0, 10.0f, false});
    CHECK(sim.look_overrides()[0].weight_at(sim.time()) == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(sim.look_overrides()[0].value_at(sim.time())[0] == doctest::Approx(0.0f));
    run(sim, 11.0f);
    CHECK(sim.look_overrides()[0].value_at(sim.time())[0] == doctest::Approx(2.0f));

    sim.execute(cmd::SetLook{"grade.saturation", 0, 0, 0, 2.0f, true});
    run(sim, 1.0f);
    CHECK(sim.look_overrides()[0].weight_at(sim.time()) == doctest::Approx(0.5f).epsilon(0.05));
    run(sim, 2.0f);
    sim.execute(cmd::SetLook{"", 0, 0, 0, 0.0f, true});
    CHECK(sim.look_overrides().empty());
}

TEST_CASE("look override: only the game, known settings and numbers; values are limited") {
    Simulation sim(SimSetup{});
    sim.submit(CommandMessage{PlayerId{1}, cmd::SetLook{"grade.saturation", 0.5f}});
    CHECK(rejections(sim) == 1);
    sim.execute(cmd::SetLook{"grade.nothing", 0.5f});
    CHECK(rejections(sim) == 1);
    sim.execute(cmd::SetLook{"grade.saturation", std::numeric_limits<float>::quiet_NaN()});
    CHECK(rejections(sim) == 1);
    CHECK(sim.look_overrides().empty());
    sim.execute(cmd::SetLook{"grade.saturation", 50.0f});
    REQUIRE(sim.look_overrides().size() == 1);
    CHECK(sim.look_overrides()[0].to[0] == 2.0f);
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.look_overrides == sim.look_overrides());
}
