// Free play's fleet (oe/sim/fleet.hpp, docs/sim.md "Purchase"): the starting fleet, buying,
// selling and the vehicles sent in.
#include "oe/model/freeplay.hpp"
#include "oe/model/ui.hpp"
#include "oe/sim/fleet.hpp"
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

model::UnitEntry vehicle(const char* id, const char* prototype, int price) {
    model::UnitEntry u;
    u.id = id;
    u.prototype = prototype;
    u.price = price;
    u.space = 2;
    return u;
}

model::UnitCatalog catalog() {
    model::UnitCatalog c;
    c.units.push_back(vehicle("RW", "Units/Fire/RW.e4p", 1500));
    c.units.push_back(vehicle("LPF", "Units/Fire/LPF.e4p", 3000));
    model::UnitEntry fmb = vehicle("FMB", "Units/Fire/FMB.e4p", 100);
    fmb.hidden = true; // not in the list: not in the fleet
    c.units.push_back(fmb);
    c.units.push_back(vehicle("NOTFREEPLAY", "", 100)); // no free-play prototype
    model::UnitEntry person = vehicle("FF", "Units/Fire/FF.e4p", 25);
    person.vehicle = false;
    c.units.push_back(person);
    return c;
}

std::size_t rejections(Simulation& sim) {
    sim.tick();
    return static_cast<std::size_t>(
        std::count_if(sim.events().begin(), sim.events().end(),
                      [](const Event& e) { return std::holds_alternative<event::CommandRejected>(e); }));
}

Fleet small_fleet(std::int32_t parking) {
    Fleet f;
    f.active = true;
    f.parking = parking;
    f.units.push_back(FleetUnit{"RW", 2, 0, 15000, 7500});
    f.units.push_back(FleetUnit{"LPF", 0, 0, 30000, 15000});
    return f;
}

ObjectId spawn_vehicle(Simulation& sim, const char* name) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "rw.e4p", name, {0, 0, 0}, 0, kHostPlayer});
    return id;
}

} // namespace

TEST_CASE("sim fleet: the starting fleet comes from freeplaybase, prices from the free-play params") {
    model::FreeplayParams params;
    params.buy_factor = 10.0f;
    params.sell_factor = 0.5f;
    params.max_parking_space = 35;
    const std::vector<model::FreeplayBaseVehicle> base{
        {"units\\fire\\rw.e4p", 3}, // case and slashes ignored
        {"Units/Fire/RW.e4p", 1},   // listed twice: added up
        {"Units/Fire/FMB.e4p", 1},  // hidden: not offered
        {"Units/Fire/Unknown.e4p", 4},
    };
    const Fleet f = make_fleet(catalog(), params, base);
    CHECK(f.active);
    CHECK(f.parking == 35);
    REQUIRE(f.units.size() == 2);
    CHECK(f.units[0] == FleetUnit{"RW", 4, 0, 15000, 7500});
    CHECK(f.units[1] == FleetUnit{"LPF", 0, 0, 30000, 15000}); // the cost price of the LPF on 090612
    CHECK(f.owned_total() == 4);
    CHECK(f.free_spaces() == 31);
    CHECK(f.find("rw") == &f.units[0]);
    CHECK(f.find("FMB") == nullptr);
}

TEST_CASE("sim fleet: only the game sets the fleet; players buy with money and free spaces") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::SetMoney{40000});

    sim.submit({PlayerId{1}, cmd::SetFleet{small_fleet(3)}}); // a player may not
    CHECK(rejections(sim) == 1);
    CHECK(!sim.fleet().active);
    sim.submit({PlayerId{1}, cmd::BuyUnit{"RW"}}); // no fleet yet
    CHECK(rejections(sim) == 1);

    sim.execute(cmd::SetFleet{small_fleet(3)});
    CHECK(sim.fleet().active);
    CHECK(sim.fleet().free_spaces() == 1);

    sim.submit({PlayerId{1}, cmd::BuyUnit{"lpf"}});
    CHECK(rejections(sim) == 0);
    CHECK(sim.money() == 10000);
    CHECK(sim.fleet().find("LPF")->owned == 1);
    CHECK(sim.fleet().free_spaces() == 0);

    sim.execute(cmd::SetMoney{100000});
    sim.submit({PlayerId{1}, cmd::BuyUnit{"RW"}}); // the base is full
    CHECK(rejections(sim) == 1);
    sim.submit({PlayerId{1}, cmd::BuyUnit{"DLK"}}); // not in the fleet
    CHECK(rejections(sim) == 1);
    CHECK(sim.money() == 100000);

    // Selling frees a space and pays the sale price.
    sim.submit({PlayerId{1}, cmd::SellUnit{"RW"}});
    CHECK(rejections(sim) == 0);
    CHECK(sim.money() == 107500);
    CHECK(sim.fleet().find("RW")->owned == 1);
    CHECK(sim.fleet().free_spaces() == 1);

    sim.execute(cmd::SetMoney{29999}); // one short
    sim.submit({PlayerId{1}, cmd::BuyUnit{"LPF"}});
    CHECK(rejections(sim) == 1);
    CHECK(sim.fleet().find("LPF")->owned == 1);
}

TEST_CASE("sim fleet: vehicles sent in count as deployed until they leave, and cannot be sold") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::SetFleet{small_fleet(10)});

    const ObjectId a = spawn_vehicle(sim, "rw_1");
    const ObjectId b = spawn_vehicle(sim, "rw_2");
    const ObjectId c = spawn_vehicle(sim, "rw_3");
    sim.submit({PlayerId{1}, cmd::DeployUnit{"RW", a}}); // the game only
    CHECK(rejections(sim) == 1);
    sim.execute(cmd::DeployUnit{"RW", a});
    sim.execute(cmd::DeployUnit{"RW", a}); // already counted
    sim.execute(cmd::DeployUnit{"RW", b});
    sim.execute(cmd::DeployUnit{"RW", c}); // only two owned
    sim.execute(cmd::DeployUnit{"RW", ObjectId{9999}});
    CHECK(rejections(sim) == 3);
    CHECK(sim.fleet_deployed("rw") == 2);

    Snapshot first;
    sim.write_snapshot(first);
    REQUIRE(first.fleet);
    CHECK(first.fleet->find("RW")->deployed == 2);
    CHECK(first.fleet->find("RW")->owned == 2);
    Snapshot again;
    sim.write_snapshot(again);
    CHECK(again.fleet == first.fleet); // unchanged: the same view, not replicated again

    // None at the base: nothing to sell.
    sim.submit({PlayerId{1}, cmd::SellUnit{"RW"}});
    CHECK(rejections(sim) == 1);

    // One leaves the map: it is back at the base.
    sim.execute(cmd::Remove{a});
    sim.tick();
    CHECK(sim.fleet_deployed("RW") == 1);
    Snapshot later;
    sim.write_snapshot(later);
    REQUIRE(later.fleet);
    CHECK(later.fleet != first.fleet);
    CHECK(later.fleet->find("RW")->deployed == 1);
    sim.submit({PlayerId{1}, cmd::SellUnit{"RW"}});
    CHECK(rejections(sim) == 0);
    CHECK(sim.fleet().find("RW")->owned == 1);
}

TEST_CASE("sim fleet: without a fleet, vehicles sent in are not counted and the game stays as before") {
    Simulation sim(SimSetup{});
    const ObjectId a = spawn_vehicle(sim, "rw_1");
    sim.execute(cmd::DeployUnit{"RW", a});
    CHECK(rejections(sim) == 0);
    CHECK(sim.fleet_deployed("RW") == 0);
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.fleet);
    CHECK(!snap.fleet->active);
}

TEST_CASE("sim fleet: SetFleet clamps what it is given") {
    Simulation sim(SimSetup{});
    Fleet f = small_fleet(-5);
    f.units[0].owned = -3;
    f.units[0].deployed = 7; // never taken from the command
    f.units[1].buy_price = -100;
    f.units[1].unit = std::string(500, 'x');
    sim.execute(cmd::SetFleet{f});
    CHECK(sim.fleet().parking == 0);
    CHECK(sim.fleet().units[0].owned == 0);
    CHECK(sim.fleet().units[0].deployed == 0);
    CHECK(sim.fleet().units[1].buy_price == 0);
    CHECK(sim.fleet().units[1].unit.size() == kMaxFleetUnitName);
}
