#include "oe/sim/simulation.hpp"

#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

using namespace oe;
using namespace oe::sim;

namespace {
model::Map train_map() {
    auto map = test::flat_map();
    auto& line = map.entities.emplace_back();
    line.kind = model::MapEntityKind::Path;
    line.name = "Train1";
    line.points = {{0, 0, 0}, {1500, 0, 0}};
    for (unsigned i = 1; i <= 3; ++i) {
        auto& car = map.objects.emplace_back();
        car.id = i;
        car.kind = model::MapObjectKind::Vehicle;
        car.name = "train1";
        car.position = {0, 100, 0};
    }
    return map;
}

SimSetup train_setup(float cycle) {
    SimSetup setup;
    setup.freeplay = true;
    setup.freeplay_params.emplace().train_cycle = cycle;
    return setup;
}
} // namespace

TEST_CASE("sim freeplay: automatic trains wait after arrival and reuse their cars") {
    Simulation sim(train_map(), train_setup(.5f));
    sim.execute(cmd::SetEventFrequency{0});
    const ObjectId lead{1}, rear{3};
    auto at = [&](ObjectId car) { return sim.world().position(sim.world().slot(car)); };
    const auto* engine = sim.world().mover(lead);
    REQUIRE(engine);
    CHECK(engine->params.mover_class == MoverClass::TrackVehicle);
    CHECK(at(lead).x == -8000);
    for (int trip = 0; trip < 2; ++trip) {
        for (int i = 0; i < 10; ++i) sim.tick();
        CHECK(engine->actions.empty());
        sim.tick();
        REQUIRE(engine->actions.size() == 1);
        CHECK(engine->actions.front().assigned_track);
        REQUIRE(engine->waggons.size() == 2);
        CHECK(engine->waggons.back() == rear);
        sim.tick();
        CHECK(at(lead).x == doctest::Approx(75));
        CHECK(at(rear).x < at(lead).x);
        CHECK(at(rear).y == 0);
        for (int i = 0; i < 100 && !engine->actions.empty(); ++i) sim.tick();
        REQUIRE(engine->actions.empty());
        CHECK(at(lead).x == doctest::Approx(6500));
        CHECK(at(rear).x > 1500);
        CHECK(sim.freeplay_events().empty());
    }
}

TEST_CASE("sim freeplay: trains require a matching open track and free play") {
    auto map = train_map();
    auto setup = train_setup(0);
    SUBCASE("campaign") { setup.freeplay = false; }
    SUBCASE("different number") { map.entities.back().name = "train2"; }
    SUBCASE("incomplete path") { map.entities.back().points.resize(1); }
    SUBCASE("loop") { map.entities.back().path_mode = 2; }
    Simulation sim(map, setup);
    sim.tick();
    const auto* car = sim.world().mover(ObjectId{1});
    REQUIRE(car);
    CHECK(car->params.mover_class != MoverClass::TrackVehicle);
    CHECK(car->actions.empty());
    CHECK(sim.world().position(car->slot).y == 100);
}
