#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <vector>

using namespace oe::sim;

TEST_CASE("sim dispatch: mixed commands report one refusal each in submission order") {
    Simulation sim(SimSetup{});
    const PlayerId guest{2};
    const ObjectId missing{42};
    const std::vector<Command> denied{
        cmd::HurtPerson{missing}, cmd::MoveTo{missing, {}}, cmd::SetMoney{0},
        cmd::SetCommandable{missing}, cmd::SetOwner{missing, guest}, cmd::SetFireParam{"unknown", 1},
        cmd::SetLight{missing},
    };
    sim.submit(cmd::SetMoney{100});
    for (const Command& command : denied) {
        sim.submit(CommandMessage{guest, command});
    }
    sim.submit(cmd::AddMoney{7});
    sim.tick();
    CHECK(sim.money() == 107);

    std::size_t next = 0;
    for (const Event& e : sim.events()) {
        const auto* refusal = std::get_if<event::CommandRejected>(&e);
        if (!refusal) continue;
        REQUIRE(next < denied.size());
        CHECK(refusal->issuer == guest);
        CHECK(refusal->command == denied[next].index());
        const bool checks_object = denied[next].holds<cmd::MoveTo>() || denied[next].holds<cmd::SetLight>();
        CHECK(refusal->reason == (checks_object ? "no such object" : "only the game may do this"));
        ++next;
    }
    CHECK(next == denied.size());
}

TEST_CASE("sim dispatch: immediate refusals reach the next snapshot once") {
    Simulation sim(SimSetup{});
    sim.execute(CommandMessage{kHostPlayer, cmd::SetMoney{123}});
    CHECK(sim.take_rejection() == "only the game may do this");
    sim.execute(cmd::SetMoney{77});
    CHECK(sim.take_rejection().empty());
    CHECK(sim.money() == 77);

    Snapshot snapshot;
    sim.tick();
    sim.write_snapshot(snapshot);
    REQUIRE(snapshot.events.size() == 1);
    const auto* refusal = std::get_if<event::CommandRejected>(&snapshot.events.front());
    REQUIRE(refusal);
    CHECK(refusal->issuer == kHostPlayer);
    CHECK(refusal->command == Command{cmd::SetMoney{123}}.index());
    sim.tick();
    sim.write_snapshot(snapshot);
    CHECK(snapshot.events.empty());
}
