// `Damaged` with real amounts, `Destroyed`, `ActionFinished` and the player list
// (docs/sim.md "Damage events and players").
#include "sim_test_maps.hpp"

#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

struct Listener {
    std::vector<ScriptEvent> got;
    Listener(Simulation& sim, std::initializer_list<const char*> names) {
        sim.set_event_handler([this](const Simulation::EventCall& call) { got.push_back(call.event); });
        for (const char* name : names) {
            sim.execute(cmd::SubscribeEvent{1, name, "OnEv", {}, {}});
        }
    }
    std::vector<ScriptEvent> of(const std::string& name) const {
        std::vector<ScriptEvent> out;
        for (const ScriptEvent& e : got) {
            if (e.name == name) out.push_back(e);
        }
        return out;
    }
};

ObjectId spawned(Simulation& sim, ObjectKind kind, const char* name) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, "p", name, {0, 0, 0}, 0, kHostPlayer});
    sim.tick();
    return id;
}

} // namespace

TEST_CASE("sim damage events: a hit that injures gives one Damaged with the health lost") {
    Simulation sim(SimSetup{});
    const ObjectId p = spawned(sim, ObjectKind::Person, "P1");
    Listener on(sim, {"Damaged", "Injured"});
    sim.execute(cmd::HurtPerson{p, InjuryReason::Shot, 300.0f});
    sim.tick();
    REQUIRE(on.of("Damaged").size() == 1);
    CHECK(on.of("Damaged")[0].value == doctest::Approx(300));
    CHECK(on.of("Damaged")[0].user == static_cast<int>(InjuryReason::Shot));

    on.got.clear();
    sim.execute(cmd::HurtPerson{p, InjuryReason::Shot, 5000.0f});
    sim.tick();
    REQUIRE(on.of("Damaged").size() == 1);
    CHECK(on.of("Damaged")[0].value == doctest::Approx(700));
    CHECK(on.of("Injured").size() == 1);
    REQUIRE(on.got.size() == 2);
    CHECK(on.got[0].name == "Damaged");

    // Lying, it loses no health.
    on.got.clear();
    sim.execute(cmd::HurtPerson{p, InjuryReason::Shot, 100.0f});
    sim.tick();
    REQUIRE(on.of("Damaged").size() == 1);
    CHECK(on.of("Damaged")[0].value == 0.0f);
}

TEST_CASE("sim damage events: nothing is noted while nobody listens") {
    Simulation sim(SimSetup{});
    const ObjectId p = spawned(sim, ObjectKind::Person, "P1");
    sim.execute(cmd::HurtPerson{p, InjuryReason::Shot, 300.0f});
    sim.tick();
    CHECK(std::none_of(sim.events().begin(), sim.events().end(), [](const Event& e) {
        return std::holds_alternative<event::DamageDone>(e);
    }));
}

TEST_CASE("sim damage events: a destroyed vehicle reports its energy once, then Destroyed") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawned(sim, ObjectKind::Vehicle, "car");
    Listener on(sim, {"Damaged", "Destroyed"});
    sim.execute(cmd::SetFireValue{car, {}, FireValue::DamageVehicle, 30});
    sim.tick();
    REQUIRE(on.of("Damaged").size() == 1);
    CHECK(on.of("Damaged")[0].value == doctest::Approx(30));
    CHECK(on.of("Destroyed").empty());

    const float left = sim.fire().energy(car);
    on.got.clear();
    sim.execute(cmd::SetFireValue{car, {}, FireValue::DestroyVehicle, 0});
    sim.tick();
    REQUIRE(on.of("Damaged").size() == 1);
    CHECK(on.of("Damaged")[0].value == doctest::Approx(left));
    CHECK(on.of("Destroyed").size() == 1);
}

TEST_CASE("sim damage events: contamination adds up and is told at most once a second") {
    Simulation sim(SimSetup{});
    const ObjectId p = spawned(sim, ObjectKind::Person, "P1");
    Listener on(sim, {"Damaged"});
    sim.execute(cmd::Contaminate{p, cmd::ContaminationKind::Chemical, true});
    const int second = static_cast<int>(1.0f / sim.dt() + 0.5f);
    for (int i = 0; i < 3 * second; ++i) {
        sim.tick();
    }
    const auto told = on.of("Damaged");
    CHECK(told.size() >= 1);
    CHECK(told.size() <= 3);
    REQUIRE(!told.empty());
    CHECK(told[0].user == static_cast<int>(InjuryReason::ContamChemical));
    CHECK(told[0].value > 0);
}

TEST_CASE("sim damage events: players join and leave") {
    Simulation sim(SimSetup{});
    CHECK(sim.players().empty());
    Listener on(sim, {"PlayerJoined", "PlayerLeft"});
    sim.execute(cmd::JoinPlayer{kHostPlayer, "Jana"});
    sim.execute(cmd::JoinPlayer{kHostPlayer, "Jana"});
    sim.execute(cmd::JoinPlayer{PlayerId{2}, "Petr"});
    sim.execute(cmd::LeavePlayer{PlayerId{2}});
    sim.execute(cmd::LeavePlayer{PlayerId{5}});
    sim.tick();
    CHECK(on.of("PlayerJoined").size() == 2);
    REQUIRE(on.of("PlayerLeft").size() == 1);
    CHECK(on.of("PlayerLeft")[0].user == 2);
    CHECK(on.of("PlayerLeft")[0].text == "Petr");
    CHECK(sim.players().at(1).connected);
    CHECK_FALSE(sim.players().at(2).connected);

    // A player may not say who is in the game.
    sim.execute({kHostPlayer, cmd::JoinPlayer{PlayerId{9}, "x"}});
    CHECK_FALSE(sim.players().contains(9));
}

TEST_CASE("sim damage events: ActionFinished names the action") {
    Simulation sim(SimSetup{});
    const ObjectId p = spawned(sim, ObjectKind::Person, "P1");
    Listener on(sim, {"ActionFinished"});
    sim.execute(cmd::TurnTo{p, {0, 500, 0}});
    for (int i = 0; i < 200 && on.got.empty(); ++i) {
        sim.tick();
    }
    REQUIRE(on.got.size() == 1);
    CHECK(on.got[0].text == "turn");
    CHECK(on.got[0].user == 1);
}
