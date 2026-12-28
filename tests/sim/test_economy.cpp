// Scripts' commands on money, the fleet and profile values (economy.cpp, docs/sim.md "Economy and
// profile").
#include "oe/sim/fleet.hpp"
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <variant>

using namespace oe;
using namespace oe::sim;

namespace {

Fleet one_unit_fleet() {
    Fleet f;
    f.active = true;
    f.parking = 5;
    f.units.push_back(FleetUnit{"RW", 2, 0, 100, 50});
    return f;
}

std::size_t rejected(Simulation& sim) {
    sim.tick();
    return static_cast<std::size_t>(
        std::count_if(sim.events().begin(), sim.events().end(),
                      [](const Event& e) { return std::holds_alternative<event::CommandRejected>(e); }));
}

} // namespace

TEST_CASE("sim economy: money never overflows") {
    Simulation sim(SimSetup{});
    constexpr auto kMax = std::numeric_limits<std::int32_t>::max();
    constexpr auto kMin = std::numeric_limits<std::int32_t>::min();
    sim.execute(cmd::SetMoney{kMax});
    sim.execute(cmd::AddMoney{kMax});
    CHECK(sim.money() == kMax);
    sim.execute(cmd::SetMoney{kMin});
    sim.execute(cmd::AddMoney{kMin});
    CHECK(sim.money() == kMin);
    sim.execute(cmd::SetFleet{one_unit_fleet()});
    sim.execute(cmd::SetMoney{kMax});
    sim.execute(cmd::SellUnit{"RW"});
    CHECK(sim.money() == kMax);
}

TEST_CASE("sim economy: owned, prices and availability change by command") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::SetFleet{one_unit_fleet()});
    sim.execute(cmd::SetMoney{1000});
    sim.execute(cmd::SetFleetOwned{"rw", 4});
    CHECK(sim.fleet().find("RW")->owned == 4);
    sim.execute(cmd::SetFleetPrice{"RW", 300, 200});
    CHECK(sim.fleet().find("RW")->buy_price == 300);
    CHECK(sim.fleet().find("RW")->sell_price == 200);

    sim.submit({PlayerId{1}, cmd::SetFleetOwned{"RW", 9}}); // a player may not
    CHECK(rejected(sim) == 1);
    sim.submit({kSystemPlayer, cmd::SetFleetOwned{"RW", -1}});
    CHECK(rejected(sim) == 1);
    sim.submit({kSystemPlayer, cmd::SetFleetPrice{"RW", -1, 0}});
    CHECK(rejected(sim) == 1);
    sim.submit({kSystemPlayer, cmd::SetFleetOwned{"NOPE", 1}});
    CHECK(rejected(sim) == 1);

    sim.execute(cmd::SetUnitAvailable{"RW", false});
    CHECK_FALSE(sim.fleet().available("rw"));
    sim.submit({PlayerId{1}, cmd::BuyUnit{"RW"}});
    CHECK(rejected(sim) == 1);
    CHECK(sim.money() == 1000);
    sim.execute(cmd::SetFleet{one_unit_fleet()}); // a new fleet keeps it out of service
    CHECK_FALSE(sim.fleet().available("RW"));
    sim.execute(cmd::SetUnitAvailable{"rw", true});
    CHECK(sim.fleet().available("RW"));

    sim.set_unit_ids({"RW"});
    sim.submit({kSystemPlayer, cmd::SetUnitAvailable{"TYPO", false}});
    CHECK(rejected(sim) == 1);
}

TEST_CASE("sim economy: profile values are plain, limited and not replicated") {
    Simulation sim(SimSetup{});
    CHECK(sim.profile_mod_count() == 0);
    sim.execute(cmd::SetProfileData{"My Mod", "score", data_int(3)});
    REQUIRE(sim.profile_mod_count() == 1);
    CHECK(sim.profile_mod_name(0) == "my_mod");
    CHECK(sim.profile_changes(0) == 1);
    sim.execute(cmd::SetProfileData{"my mod", "score", data_int(3)}); // the same value: no change
    CHECK(sim.profile_changes(0) == 1);
    REQUIRE(sim.profile_values(0).size() == 1);
    CHECK(sim.world().data().view()->entries.empty());

    sim.submit({kSystemPlayer, cmd::SetProfileData{"m", "v", data_vector({1, 2, 3})}});
    CHECK(rejected(sim) == 1);
    sim.submit({kSystemPlayer, cmd::SetProfileData{"m", "s", data_string(std::string(kMaxProfileString + 1, 'a'))}});
    CHECK(rejected(sim) == 1);
    sim.submit({kSystemPlayer, cmd::SetProfileData{"m", "s", data_string("\xff")}});
    CHECK(rejected(sim) == 1);
    sim.submit({PlayerId{1}, cmd::SetProfileData{"m", "k", data_int(1)}});
    CHECK(rejected(sim) == 1);
    CHECK(sim.profile_mod_count() == 1); // a refused write makes no mod

    sim.execute(cmd::RemoveProfileData{"My Mod", "score"});
    CHECK(sim.profile_values(0).empty());
    CHECK(sim.profile_changes(0) == 2);
}

TEST_CASE("sim economy: mod names are made safe for file names") {
    CHECK(profile_mod_id("../../etc") == "______etc");
    CHECK(profile_mod_id("a\\b/c") == "a_b_c");
    CHECK(profile_mod_id("CON") == "_con");
    CHECK(profile_mod_id("lpt1") == "_lpt1");
    CHECK(profile_mod_id("") == "mod");
    CHECK(profile_mod_id(std::string(200, 'x')).size() == kMaxProfileModId);
}
