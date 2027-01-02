// Water and air: landing stages, diving, boats, rescue helicopters, bridge points.
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <limits>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup setup() {
    SimSetup s;
    model::UnitPrototype person;
    person.person = model::PersonPrototype{};
    s.units["p.e4p"] = person;
    model::UnitPrototype heli;
    heli.type = 102; // VT_THW_FGRT_BH
    heli.mover_class = model::MoverClass::Airplane;
    s.units["heli.e4p"] = heli;
    model::UnitPrototype boat;
    boat.type = 12;
    boat.mover_class = model::MoverClass::Boat;
    s.units["boat.e4p"] = boat;
    s.vehicle_sizes["heli.e4p"] = {600, 120};
    s.vehicle_sizes["boat.e4p"] = {600, 120};
    return s;
}

model::Map water_map() {
    auto map = test::flat_map();
    test::set_area(map, 0, 120, 255, 135, 253); // water: y from -128 to +128
    model::MapEntity stage;
    stage.kind = model::MapEntityKind::WaitingPoint;
    stage.id = 77;
    stage.name = "tfmb1";
    stage.waiting = model::MapWaitingPoint{{0, 1, 0}, {1000, 600, 0}, 300, 6};
    map.entities.push_back(stage);
    model::MapEntity civil = stage;
    civil.id = 78;
    civil.waiting->type = 0;
    map.entities.push_back(civil);
    model::MapEntity bridge;
    bridge.kind = model::MapEntityKind::Trigger;
    bridge.id = 90;
    bridge.name = "Bridge_Install_1";
    bridge.points = {{-800, 0, 0}};
    map.entities.push_back(bridge);
    return map;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, "", at, 0, kNoPlayer});
    return id;
}

void run(Simulation& sim, float seconds) {
    for (int i = 0, n = static_cast<int>(seconds / sim.dt()); i < n; ++i) {
        sim.tick();
    }
}

} // namespace

TEST_CASE("water air: a vehicle high above a river can still be cut open") {
    Simulation sim(water_map(), setup());
    const auto wreck = spawn(sim, ObjectKind::Vehicle, "wreck", {100, 0, 1200});
    CHECK_FALSE(sim.inside_water(wreck));
    sim.execute(cmd::SetWaterAir{wreck, WaterAirValue::InsideWater, 1});
    CHECK(sim.inside_water(wreck));
}

TEST_CASE("water air: a completed dive marks the nearby occupied wreck for crane recovery") {
    Simulation sim(water_map(), setup());
    const auto diver = spawn(sim, ObjectKind::Person, "p.e4p", {});
    const auto wreck = spawn(sim, ObjectKind::Vehicle, "wreck", {100, 0, 0});
    const auto driver = spawn(sim, ObjectKind::Person, "p.e4p", {});
    sim.execute(cmd::SetEnclosedPerson{wreck, driver});
    REQUIRE(sim.inside_water(wreck));
    sim.execute(cmd::WaterAirAction{diver, WaterAirKind::Dive, {}, 1, ActionInsert::NewList});
    run(sim, 0.5f);
    CHECK((sim.object_flags(wreck) & 2048) == 0);
    run(sim, 1);
    CHECK((sim.object_flags(wreck) & 2048) != 0);
    CHECK(sim.world().mover(wreck)->enclosed_person == driver);
}

TEST_CASE("water air: landing stages come from typed waiting points and are free until a vehicle stands on them") {
    Simulation sim(water_map(), setup());
    REQUIRE(sim.landing_stages().size() == 1);
    sim.execute(cmd::SetWaitingPointActive{"TFMB1", false});
    CHECK_FALSE(sim.landing_stage_free(sim.landing_stages()[0]));
    CHECK(sim.nearest_landing_stage(true, {1000, 600, 0}, 300, false) == nullptr);
    sim.execute(cmd::SetWaitingPointActive{"tfmb1", true});
    CHECK(sim.landing_stages()[0].trailer);
    CHECK(sim.nearest_landing_stage(true, {1000, 100, 0}, 300, true) != nullptr); // 500 from the centre: within r + reach
    CHECK(sim.nearest_landing_stage(false, {1000, 600, 0}, 300, true) == nullptr);
    spawn(sim, ObjectKind::Vehicle, "boat.e4p", {1000, 700, 0});
    CHECK_FALSE(sim.landing_stage_free(sim.landing_stages()[0]));
    REQUIRE(sim.bridge_points().size() == 1);
    CHECK(sim.bridge_point_free(sim.bridge_points()[0]));
    CHECK(sim.exists_dive_area());
}

TEST_CASE("water air: a diver goes under in water only, and surfaces") {
    Simulation sim(water_map(), setup());
    const ObjectId in = spawn(sim, ObjectKind::Person, "p.e4p", {0, 0, 0});
    const ObjectId out = spawn(sim, ObjectKind::Person, "p.e4p", {0, 1500, 0});
    CHECK(sim.is_submergible({0, 0, 0}));
    CHECK_FALSE(sim.is_submergible({0, 1500, 0}));
    CHECK(sim.inside_water(in));
    CHECK_FALSE(sim.inside_water(out));
    sim.execute(cmd::WaterAirAction{in, WaterAirKind::Dive, kNoObject, 1.0f, ActionInsert::NewList});
    sim.execute(cmd::WaterAirAction{out, WaterAirKind::Dive, kNoObject, 1.0f, ActionInsert::NewList});
    run(sim, 0.5f);
    CHECK(sim.world().water_air(in).inside_water == 1);
    CHECK(sim.world().water_air(out).inside_water == -1);
    run(sim, 1.0f);
    CHECK(sim.world().water_air(in).inside_water == -1);
    CHECK(sim.world().mover(in)->actions.empty());
    sim.execute(cmd::SetWaterAir{out, WaterAirValue::InsideWater, 1});
    CHECK(sim.inside_water(out));
}

TEST_CASE("water air: landing stage uses the chosen 3D range and enabled state") {
    auto map = water_map();
    auto& point = *map.entities.front().waiting;
    point.click_radius = 350;
    point.active = false;
    Simulation sim(map, setup());
    CHECK_FALSE(sim.stage_at(true, point.centre, true));
    sim.execute(cmd::SetWaitingPointActive{"tfmb1", true});
    REQUIRE(sim.stage_at(true, {1000, 600, 350}, true));
    CHECK_FALSE(sim.stage_at(true, {1000, 600, 351}, true));
    CHECK_FALSE(sim.stage_at(true, {1000, 600, 301}, false));
    REQUIRE(sim.stage_at(true, {1000, 600, 300}, false));
    CHECK_FALSE(sim.stage_at(false, point.centre, true));
    CHECK_FALSE(sim.stage_at(true, {1000, 900, 200}, true));
}

TEST_CASE("water air: a boat outside a stage cannot put people on an arbitrary shore") {
    Simulation sim(water_map(), setup());
    const ObjectId boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {});
    const ObjectId person = spawn(sim, ObjectKind::Person, "p.e4p", {});
    sim.execute(cmd::SetMaxPassengers{boat, 1, true});
    sim.execute(cmd::AddPassenger{boat, person});
    REQUIRE(sim.world().mover(person)->vehicle == boat);
    sim.execute(cmd::WaterAirAction{boat, WaterAirKind::EmptyBoat, kNoObject, 0, ActionInsert::NewList});
    run(sim, 0.5f);
    CHECK(sim.world().mover(person)->vehicle == boat);
    CHECK(sim.world().mover(boat)->passengers.size() == 1);
}

TEST_CASE("water air: only a diver can leave a boat individually and enters at the waterline") {
    auto map = water_map();
    auto& liquid = map.entities.emplace_back();
    liquid.kind = model::MapEntityKind::Liquid;
    liquid.area = model::MapPolygon{{{-800, -128, 40}, {800, -128, 40}, {800, 128, 40}, {-800, 128, 40}}, {}, {}};
    Simulation sim(map, setup());
    const auto boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {0, 0, 40});
    const auto person = spawn(sim, ObjectKind::Person, "p.e4p", {});
    sim.execute(cmd::SetMaxPassengers{boat, 1, true});
    sim.execute(cmd::AddPassenger{boat, person});
    const auto& world = sim.world();
    REQUIRE(world.mover(person)->vehicle == boat);
    sim.execute(cmd::AssignCommand{person, "Dive"});
    sim.execute(cmd::LeaveVehicle{person});
    SUBCASE("swimming capability lost before the queued exit runs") {
        sim.execute(cmd::RemoveCommand{person, "Dive"});
        run(sim, 0.5f);
        CHECK(world.mover(person)->vehicle == boat);
        CHECK(world.mover(boat)->passengers == std::vector{person});
        CHECK((world.flags(world.slot(person)) & kInVehicle) != 0);
    }
    SUBCASE("an individual exit cannot take a carried patient into the water") {
        const auto patient = spawn(sim, ObjectKind::Person, "p.e4p", {});
        sim.execute(cmd::SetMaxTransports{boat, 1});
        sim.execute(cmd::AddTransport{boat, patient});
        sim.execute(cmd::SetCarried{patient, person, true});
        REQUIRE(sim.persons().find(person)->carrying == patient);
        run(sim, 0.5f);
        CHECK(world.mover(person)->vehicle == boat);
        CHECK(world.mover(patient)->vehicle == boat);
    }
    SUBCASE("a diver can swim from the hull") {
        run(sim, 0.5f);
        CHECK_FALSE(world.mover(person)->vehicle);
        CHECK(world.mover(boat)->passengers.empty());
        CHECK(sim.inside_water(person));
        CHECK(world.position(world.slot(person)).z == doctest::Approx(40));
    }
}

TEST_CASE("water air: hull and crew placement respect house collisions at the landing stage") {
    auto map = water_map();
    map.entities.front().waiting = model::MapWaitingPoint{{0, -1, 0}, {0, 130, 0}, 250, 7};
    auto& building = map.objects.emplace_back();
    building.kind = model::MapObjectKind::House;
    building.prototype = "hall";
    building.bounds = {{-600, -600, 0}, {600, 600, 400}};
    auto settings = setup();
    const auto place = [&](bool clear) {
        Simulation sim(map, settings);
        const auto boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {1000, 0, 0});
        CHECK(sim.place_free(boat, {}, 0) == clear);
        const auto crew = spawn(sim, ObjectKind::Person, "p.e4p", {1200, 0, 0});
        const Vec3 bank{0, 330, 0};
        const auto spot = sim.free_places(crew, {&bank, 1}, bank, 0, 200, 0, 0, true);
        REQUIRE(spot.size() == 1);
        CHECK(spot.front().has_value() == clear);
    };
    SUBCASE("a full building occupies both positions") { place(false); }
    SUBCASE("the prototype disables collision") {
        settings.units["hall"].collision = false;
        place(true);
    }
    SUBCASE("the actual wall is beside the ramp") {
        settings.collision["hall"].push_back({model::CollisionShape::Type::Box, {500, 0, 80}, {5, 550, 80}, {}});
        place(true);
    }
}

TEST_CASE("water air: a blocked shore cancels boat removal and a new order can retry") {
    auto map = water_map();
    map.entities.front().waiting = model::MapWaitingPoint{{0, -1, 0}, {0, 130, 0}, 250, 7};
    auto settings = setup();
    settings.vehicle_sizes["truck.e4p"] = {600, 600};
    Simulation sim(map, settings);
    const auto& world = sim.world();
    const auto boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {});
    const auto crew = spawn(sim, ObjectKind::Person, "p.e4p", {});
    const auto truck = spawn(sim, ObjectKind::Vehicle, "truck.e4p", {0, 330, 0});
    sim.execute(cmd::SetMaxPassengers{boat, 1, true});
    sim.execute(cmd::AddPassenger{boat, crew});
    REQUIRE(world.mover(crew)->vehicle == boat);
    const auto recover = [&] {
        sim.execute(cmd::WaterAirAction{boat, WaterAirKind::EmptyBoat, {}, 0, ActionInsert::NewList});
        sim.execute(cmd::DeleteOwner{boat, ActionInsert::Append});
        REQUIRE(world.mover(boat)->actions.size() == 2);
        run(sim, 0.5f);
    };
    recover();
    REQUIRE(world.exists(boat));
    REQUIRE(world.exists(crew));
    CHECK(world.mover(boat)->actions.empty());
    CHECK(world.mover(crew)->vehicle == boat);
    sim.execute(cmd::SetPosition{truck, {1500, 330, 0}});
    recover();
    CHECK_FALSE(world.exists(boat));
    REQUIRE(world.exists(crew));
    CHECK_FALSE(world.mover(crew)->vehicle);
    CHECK_FALSE(sim.inside_water(crew));
}

TEST_CASE("water air: a boat puts everyone ashore") {
    auto map = water_map();
    map.entities.front().waiting = model::MapWaitingPoint{{0, -1, 0}, {0, 130, 0}, 250, 7};
    Simulation sim(map, setup());
    const ObjectId boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {0, 0, 0});
    const ObjectId p = spawn(sim, ObjectKind::Person, "p.e4p", {10, 0, 0});
    sim.execute(cmd::SetMaxPassengers{boat, 2, true});
    sim.execute(cmd::AddPassenger{boat, p});
    const auto second = spawn(sim, ObjectKind::Person, "p.e4p", {20, 0, 0});
    sim.execute(cmd::AddPassenger{boat, second});
    REQUIRE(sim.world().mover(second)->vehicle == boat);
    REQUIRE(sim.world().mover(p)->vehicle == boat);
    sim.execute(cmd::WaterAirAction{boat, WaterAirKind::EmptyBoat, kNoObject, 0, ActionInsert::NewList});
    run(sim, 0.5f);
    CHECK(!sim.world().mover(p)->vehicle);
    CHECK(sim.world().mover(boat)->passengers.empty());
    const auto shore = sim.world().position(sim.world().slot(p));
    const auto other = sim.world().position(sim.world().slot(second));
    CHECK_FALSE(sim.world().mover(second)->vehicle);
    CHECK(distance_xy(shore, other) >= 45);
    CHECK(shore.y > 128);
    CHECK(other.y > 128);
    CHECK(sim.grid().passable(MoverClass::Squad, shore.x, shore.y));
}

TEST_CASE("water air: landing checks service roles and tries the four footprint axes in order") {
    auto options = setup();
    options.vehicle_sizes["truck"] = {120, 120};
    Simulation sim(options);
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {1000, 0, 0});
    const auto truck = spawn(sim, ObjectKind::Vehicle, "truck", {300, 0, 0});
    CHECK(sim.valid_landing_angle(truck, {}, {}) < 0);
    CHECK(sim.valid_landing_angle(heli, truck, {}) == 45);
    sim.execute(cmd::SetPosition{truck, {0, 0, 0}});
    CHECK(sim.valid_landing_angle(heli, {}, {}) < 0);
    sim.execute(cmd::SetPosition{truck, {0, 1000, 0}});
    CHECK(sim.valid_landing_angle(heli, {}, {}) == 0);
    sim.execute(cmd::SetVehicleRole{heli, model::vehicle_type::kTvHeli});
    CHECK(sim.valid_landing_angle(heli, {}, {}) < 0);
}

TEST_CASE("water air: a custom rotor timeline controls takeoff and release after landing") {
    auto options = setup();
    auto& aircraft = options.units["heli.e4p"];
    aircraft.rotor_start_seconds = 1.5f;
    aircraft.rotor_stop_seconds = 2.5f;
    Simulation sim(options);
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {});
    const auto height = [&] { return sim.world().position(sim.world().slot(heli)).z; };
    sim.execute(cmd::FlyTo{heli, {}, false, -1});
    run(sim, 1);
    CHECK(height() == 0);
    run(sim, 1);
    CHECK(height() > 0);
    run(sim, 5);
    sim.execute(cmd::FlyTo{heli, {}, true, 0});
    for (int i = 0; i < 150 && height() > 0; ++i) sim.tick();
    REQUIRE(height() == 0);
    run(sim, 2);
    REQUIRE_FALSE(sim.world().mover(heli)->actions.empty());
    CHECK(sim.world().mover(heli)->actions.front().phase == kFlightStopping);
    run(sim, 1);
    CHECK(sim.world().mover(heli)->actions.empty());
}

TEST_CASE("water air: helicopter flight waits for start and stop clips and flares near the ground") {
    auto options = setup();
    options.units["heli.e4p"].animations = {"start", "stop"};
    Simulation sim(options);
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {});
    const auto at = [&] { return sim.world().position(sim.world().slot(heli)); };
    sim.execute(cmd::FlyTo{heli, {}, false, -1});
    run(sim, 2.5f);
    CHECK(at().z == 0);
    REQUIRE_FALSE(sim.world().mover(heli)->actions.empty());
    CHECK(sim.world().mover(heli)->actions.front().phase == kFlightStarting);
    run(sim, 5);
    REQUIRE(at().z == doctest::Approx(Simulation::kFlyHeight));
    sim.execute(cmd::FlyTo{heli, {}, true, kPi / 2});
    sim.tick();
    CHECK(at().z == doctest::Approx(970));
    CHECK(sim.world().mover(heli)->heading == doctest::Approx(0.f)); // approach already fits
    for (int i = 0; i < 80 && at().z > 250; ++i) sim.tick();
    const float z = at().z;
    REQUIRE(z > 200);
    sim.tick();
    CHECK(z - at().z == doctest::Approx(30 * z / 500));
    run(sim, 3);
    REQUIRE(at().z == 0);
    REQUIRE_FALSE(sim.world().mover(heli)->actions.empty());
    CHECK(sim.world().mover(heli)->actions.front().phase == kFlightStopping);
    run(sim, 7);
    CHECK(sim.world().mover(heli)->actions.empty());
}

TEST_CASE("water air: blocked approach turns toward the nearer clear end of the landing axis") {
    auto options = setup();
    options.vehicle_sizes["truck"] = {80, 80};
    Simulation sim(options);
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {0, 0, 500});
    sim.execute(cmd::SetHeading{heli, 2 * kPi / 3});
    spawn(sim, ObjectKind::Vehicle, "truck", {-125, 216, 0});
    REQUIRE(sim.valid_landing_angle(heli, {}, {}) == 0);
    sim.execute(cmd::FlyTo{heli, {}, true, 0});
    sim.tick();
    const auto* mover = sim.world().mover(heli);
    REQUIRE_FALSE(mover->actions.empty());
    CHECK(mover->actions.front().phase == kFlightTurning);
    CHECK(mover->heading == doctest::Approx(2 * kPi / 3 + 0.3f));
    CHECK(sim.world().position(mover->slot).z == 500);
    run(sim, 6);
    CHECK_FALSE(mover->airborne);
    CHECK(std::abs(mover->heading) == doctest::Approx(kPi));
}

TEST_CASE("water air: the tail must clear the opposite heading before a shorter landing turn") {
    auto options = setup();
    options.vehicle_sizes["truck"] = {80, 80};
    options.load_prototype = [](const std::string& path) {
        model::PrototypeData data;
        if (path == "Heli.e4p") {
            data.airframe.push_back({model::CollisionShape::Type::Box, {-250, 0, 60}, {50, 40, 35}, {}});
        }
        return data;
    };
    Simulation sim(options);
    const auto heli = spawn(sim, ObjectKind::Vehicle, "Heli.e4p", {0, 0, 500});
    sim.execute(cmd::SetHeading{heli, 2 * kPi / 3});
    spawn(sim, ObjectKind::Vehicle, "truck", {125, -216, 0}); // approach
    spawn(sim, ObjectKind::Vehicle, "truck", {250, 0, 0});    // opposite
    REQUIRE(sim.valid_landing_angle(heli, {}, {}) == 0);
    sim.execute(cmd::FlyTo{heli, {}, true, 0});
    sim.tick();
    const auto* mover = sim.world().mover(heli);
    CHECK(mover->heading == doctest::Approx(2 * kPi / 3 - 0.3f));
    run(sim, 6);
    CHECK_FALSE(mover->airborne);
    CHECK(mover->heading == doctest::Approx(0.f));
}

TEST_CASE("water air: a helicopter checks each descent step and does not climb through another aircraft") {
    auto site = test::flat_map();
    auto options = setup();
    options.collision["beam"].push_back({model::CollisionShape::Type::Box, {}, {400, 40, 20}, {}});
    auto& beam = site.objects.emplace_back();
    beam.prototype = "beam";
    beam.position = {0, 0, 420};
    beam.id = 1;
    Simulation sim(site, options);
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {0, 0, 900});
    REQUIRE(sim.valid_landing_angle(heli, {}, {}) == 0); // clear at ground level
    sim.execute(cmd::FlyTo{heli, {}, true, 0});
    const auto at = [&] { return sim.world().position(sim.world().slot(heli)); };
    run(sim, 0.5f);
    CHECK(at().z < 900);
    CHECK(at().z >= 440);
    SUBCASE("climb clear") {
        // It waits above the obstruction for a few seconds before it gives up.
        run(sim, 3.5f);
        CHECK(at().z >= 440);
        CHECK(at().z <= 460);
        CHECK_FALSE(sim.world().mover(heli)->actions.empty());
        run(sim, 2.5f);
        CHECK(at().z == Simulation::kFlyHeight);
    }
    SUBCASE("hold between the two obstructions") {
        spawn(sim, ObjectKind::Vehicle, "heli.e4p", {0, 0, 800});
        run(sim, 6);
        CHECK(at().z >= 440);
        CHECK(at().z <= 625);
    }
    CHECK(sim.world().mover(heli)->airborne);
    CHECK(sim.world().mover(heli)->actions.empty());
}

TEST_CASE("water air: a beam obstructs the engineer even when the ground below is clear") {
    auto site = test::flat_map();
    auto options = setup();
    options.collision["beam"].push_back({model::CollisionShape::Type::Box, {}, {400, 40, 20}, {}});
    auto& beam = site.objects.emplace_back();
    beam.prototype = "beam";
    beam.position = {0, 0, 420};
    beam.id = 1;
    Simulation sim(site, options);
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {0, 0, 900});
    const auto engineer = spawn(sim, ObjectKind::Person, "p.e4p", {});
    sim.execute(cmd::AssignCommand{engineer, "Repair"});
    sim.execute(cmd::AddPassenger{heli, engineer});
    REQUIRE(sim.valid_engineer_drop(heli, {}));
    sim.execute(cmd::WaterAirAction{heli, WaterAirKind::LetDownEngineer, {}});
    run(sim, 3);
    CHECK(sim.world().mover(heli)->actions.empty());
    CHECK(sim.world().mover(engineer)->vehicle == heli);
}

TEST_CASE("water air: the clicked surface permits landing on a deck over water") {
    auto map = water_map();
    auto& pad = map.objects.emplace_back();
    pad.id = 1;
    pad.prototype = pad.name = "pad";
    pad.position = {0, 0, 150};
    model::TerrainTypes types;
    auto& deck = types.types.emplace_back();
    deck.name = "Landing";
    deck.speed[static_cast<std::size_t>(MoverClass::HeliLanding)] = 1;
    types.types.emplace_back().name = "Blocked";
    auto options = setup();
    options.terrain_types = &types;
    options.units["pad"].surface_terrain = "Landing";
    options.units["blocked"].surface_terrain = "Blocked";
    options.collision["pad"].push_back({model::CollisionShape::Type::Box, {}, {400, 350, 50}, {}});
    Simulation sim(map, options);
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {0, 0, 800});
    const auto blocked = spawn(sim, ObjectKind::Object, "blocked", {0, 1000, 0});
    const auto deck_id = sim.world().find_by_name("pad");
    REQUIRE(deck_id);
    CHECK(sim.valid_landing_angle(heli, blocked, {0, 1000, 0}) < 0);
    CHECK(sim.valid_landing_angle(heli, {}, {0, 0, 200}) < 0);
    CHECK(sim.valid_landing_angle(heli, deck_id, {0, 0, 200}) == 0);
    CHECK(sim.landing_height({0, 0, 100}) == 0);
    sim.execute(cmd::FlyTo{heli, {0, 0, 200}, true, 0});
    run(sim, 6);
    CHECK(sim.world().position(sim.world().slot(heli)).z == 200);
    CHECK(helicopter_on_ground(sim, heli));
    CHECK_FALSE(sim.world().mover(heli)->airborne);
}

TEST_CASE("water air: a passing pedestrian delays touchdown without cancelling it") {
    Simulation sim(setup());
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {0, 0, 100});
    const auto walker = spawn(sim, ObjectKind::Person, "p.e4p", {});
    sim.execute(cmd::FlyTo{heli, {}, true, 0});
    run(sim, 0.25f);
    CHECK(sim.world().position(sim.world().slot(heli)).z >= 90);
    sim.execute(cmd::SetPosition{walker, {0, 500, 0}});
    run(sim, 3);
    CHECK(helicopter_on_ground(sim, heli));
}

TEST_CASE("water air: grounded land here skips the shutdown sequence") {
    Simulation sim(setup());
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {});
    sim.execute(cmd::FlyTo{heli, {}, true, 0});
    sim.tick();
    CHECK(sim.world().mover(heli)->actions.empty());
}

TEST_CASE("water air: a helicopter climbs back to cruise if its landing site becomes blocked") {
    Simulation sim(setup());
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {0, 0, 300});
    sim.execute(cmd::FlyTo{heli, {}, true, 0});
    sim.tick();
    REQUIRE(sim.world().position(sim.world().slot(heli)).z == doctest::Approx(282));
    spawn(sim, ObjectKind::Vehicle, "truck", {});
    run(sim, 6);
    CHECK(sim.world().mover(heli)->actions.empty());
    CHECK(sim.world().mover(heli)->airborne);
    CHECK(sim.world().position(sim.world().slot(heli)).z == doctest::Approx(Simulation::kFlyHeight));
}

TEST_CASE("water air: a helicopter's special lights are its searchlight") {
    Simulation sim(water_map(), setup());
    const ObjectId heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {0, 1000, 0});
    const ObjectId p = spawn(sim, ObjectKind::Person, "p.e4p", {600, 1000, 0});
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.searchlights.empty());
    sim.execute(cmd::SetLight{heli, LightKind::Special, 1});
    sim.execute(cmd::WaterAirAction{heli, WaterAirKind::HeliFollow, p, 0, ActionInsert::NewList});
    run(sim, 0.2f);
    sim.write_snapshot(snap);
    REQUIRE(snap.searchlights.size() == 1);
    CHECK(snap.searchlights[0].id == heli);
    CHECK(snap.searchlights[0].target == p);
    CHECK(sim.world().lights(heli).searchlight);
    sim.execute(cmd::SetLight{heli, LightKind::Special, 0});
    run(sim, 0.2f);
    sim.write_snapshot(snap);
    CHECK(snap.searchlights.empty());
}

TEST_CASE("water air: only a free play police helicopter stops a getaway at follow arrival") {
    auto options = setup();
    options.freeplay = true;
    options.units["heli.e4p"].type = model::vehicle_type::kPoliceHeli;
    bool getaway = true;
    SUBCASE("police helicopter reaches an occupied getaway") {}
    SUBCASE("mission scripts control campaign outcomes") { options.freeplay = false; }
    SUBCASE("a rescue helicopter keeps following") {
        options.units["heli.e4p"].type = model::vehicle_type::kThwRescueHeli;
    }
    SUBCASE("ordinary traffic keeps its orders") { getaway = false; }
    bool driving = true;
    SUBCASE("a getaway still waiting at the scene is not a chase") {
        driving = false;
    }
    Simulation sim(water_map(), options);
    const auto car = spawn(sim, ObjectKind::Vehicle, "car", {0, 1000, 0});
    const auto driver = spawn(sim, ObjectKind::Person, "p.e4p", {0, 1000, 0});
    sim.execute(cmd::SetPersonValue{driver, PersonValue::Role, static_cast<float>(PersonRole::Gangster)});
    sim.execute(cmd::AddPassenger{car, driver});
    if (getaway) sim.execute(cmd::SetVehicleRole{car, model::vehicle_type::kGangsterGetaway});
    if (driving) {
        sim.execute(cmd::SetMaxSpeed{car, 100});
        sim.execute(cmd::MoveTo{car, {3000, 1000, 0}, ActionInsert::NewList});
    } else {
        sim.execute(cmd::Wait{car, 30});
    }
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {1000, 1000, 0});
    sim.execute(cmd::WaterAirAction{heli, WaterAirKind::HeliFollow, car, 0, ActionInsert::NewList});
    sim.tick();
    CHECK(sim.follow_target(heli) == car); // still taking off
    CHECK_FALSE(sim.world().mover(car)->gave_up);
    run(sim, 0.6f);
    CHECK_FALSE(sim.world().mover(car)->gave_up); // barely off the ground
    run(sim, 6);
    if (options.freeplay && getaway && driving &&
        options.units["heli.e4p"].type == model::vehicle_type::kPoliceHeli) {
        CHECK(sim.follow_target(heli) == kNoObject);
        CHECK(sim.world().mover(car)->gave_up);
        CHECK(sim.world().mover(car)->actions.empty());
        CHECK_FALSE(sim.world().mover(driver)->vehicle);
        CHECK(sim.persons().find(driver)->fleeing);
    } else {
        CHECK(sim.follow_target(heli) == car);
        CHECK_FALSE(sim.world().mover(car)->gave_up);
        CHECK_FALSE(sim.world().mover(car)->actions.empty());
        CHECK(sim.world().mover(driver)->vehicle == car);
    }
}

TEST_CASE("water air: a helicopter following a near target still climbs to cruise height") {
    Simulation sim(water_map(), setup());
    const auto person = spawn(sim, ObjectKind::Person, "p.e4p", {200, 1000, 0});
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {0, 1000, 0});
    sim.execute(cmd::WaterAirAction{heli, WaterAirKind::HeliFollow, person, 0, ActionInsert::NewList});
    run(sim, 8);
    const auto slot = sim.world().slot(heli);
    CHECK(sim.world().position(slot).z > Simulation::kFlyHeight * 0.9f);
}

TEST_CASE("water air: a rescue helicopter hoists a person, lowers its engineer, follows") {
    Simulation sim(water_map(), setup());
    const ObjectId heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {0, 1000, 0});
    const ObjectId p = spawn(sim, ObjectKind::Person, "p.e4p", {600, 1000, 0});
    const auto engineer = spawn(sim, ObjectKind::Person, "p.e4p", {0, 1000, 0});
    sim.execute(cmd::AddPassenger{heli, engineer});
    CHECK_FALSE(sim.has_engineer_on_board(heli));
    sim.execute(cmd::AssignCommand{engineer, "rEpAiR"});
    CHECK(sim.has_engineer_on_board(heli));
    CHECK(sim.valid_engineer_drop(heli, {0, 1000, 0}));
    CHECK(sim.valid_landing_angle(heli, kNoObject, {0, 1000, 0}) >= 0);
    CHECK(sim.valid_landing_angle(heli, kNoObject, {0, 0, 0}) < 0); // water

    sim.execute(cmd::WaterAirAction{heli, WaterAirKind::HeliFollow, p, 0, ActionInsert::NewList});
    run(sim, 0.2f);
    CHECK(sim.follow_target(heli) == p);
    run(sim, 8);
    CHECK(distance_xy(sim.world().position(sim.world().slot(heli)), sim.world().position(sim.world().slot(p))) < 450);

    sim.execute(cmd::SetPosition{heli, {600, 1000, 500}});
    sim.execute(cmd::WaterAirAction{heli, WaterAirKind::LiftWithRope, p, 0, ActionInsert::NewList});
    run(sim, 4);
    CHECK(sim.world().mover(p)->vehicle == heli);
    CHECK(sim.world().mover(heli)->stretcher_patient == p);
    CHECK(sim.world().mover(heli)->transports.empty());
    CHECK(sim.follow_target(heli) == kNoObject);

    const cmd::WaterAirAction lower{heli, WaterAirKind::LetDownEngineer, kNoObject, 0, ActionInsert::NewList};
    sim.execute(lower);
    run(sim, 1);
    Snapshot view;
    sim.write_snapshot(view);
    const auto* lowering = view.find(engineer);
    REQUIRE(lowering);
    CHECK(lowering->position.z > 0);
    CHECK(lowering->position.z < 500);
    CHECK((lowering->flags & (kHidden | kInVehicle | kCommandable)) == 0);
    CHECK((lowering->flags & kNotSelectable) != 0);
    CHECK(sim.world().mover(engineer)->vehicle == heli);
    sim.execute(cmd::ClearActions{heli});
    sim.write_snapshot(view);
    REQUIRE(view.find(engineer));
    CHECK((view.find(engineer)->flags & kInVehicle) != 0);
    CHECK(sim.has_engineer_on_board(heli));
    sim.execute(lower);
    run(sim, 5);
    CHECK_FALSE(sim.has_engineer_on_board(heli));
    CHECK_FALSE(sim.world().mover(engineer)->vehicle);
    CHECK(sim.world().position(sim.world().slot(engineer)).z == doctest::Approx(0));
    sim.execute(cmd::AddPassenger{heli, engineer});
    CHECK(sim.has_engineer_on_board(heli));
    sim.execute(cmd::RemoveCommand{engineer, "Repair"});
    CHECK_FALSE(sim.has_engineer_on_board(heli));
}

TEST_CASE("water air: engineer detection follows the mod's live repair command list") {
    auto options = setup();
    options.compat.lists["repair_commands"] = {"FixTruck"};
    Simulation sim(options);
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {});
    const auto crew = spawn(sim, ObjectKind::Person, "p.e4p", {});
    sim.execute(cmd::AddPassenger{heli, crew});
    sim.execute(cmd::AssignCommand{crew, "Repair"});
    CHECK_FALSE(sim.has_engineer_on_board(heli));
    sim.execute(cmd::AssignCommand{crew, "fixtruck"});
    CHECK(sim.has_engineer_on_board(heli));
    sim.execute(cmd::RemoveCommand{crew, "FixTruck"});
    CHECK_FALSE(sim.has_engineer_on_board(heli));
}

TEST_CASE("water air: technical helicopter holds one rope patient separately until ground release") {
    auto options = setup();
    options.freeplay = true;
    options.freeplay_params.emplace().injured_saved_reward = 83;
    Simulation sim(water_map(), options);
    const auto& w = sim.world();
    const auto heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {400, 1000, 300});
    const auto engineer = spawn(sim, ObjectKind::Person, "p.e4p", {400, 1000, 0});
    const auto patient = spawn(sim, ObjectKind::Person, "p.e4p", {400, 1000, 0});
    sim.execute(cmd::InjurePerson{patient, InjuryReason::Energy});
    sim.execute(cmd::AssignCommand{engineer, "Repair"});
    const auto lift = [&](ObjectId target) {
        sim.execute(cmd::WaterAirAction{heli, WaterAirKind::LiftWithRope, target});
        run(sim, 4);
    };
    lift(patient);
    CHECK_FALSE(w.mover(patient)->vehicle);
    sim.execute(cmd::AddPassenger{heli, engineer});
    const auto other = spawn(sim, ObjectKind::Person, "p.e4p", {3000, 1000, 0});
    lift(other);
    CHECK_FALSE(w.mover(other)->vehicle);
    CHECK(w.mover(heli)->actions.empty());
    lift(patient);
    REQUIRE(w.mover(heli)->stretcher_patient == patient);
    REQUIRE(w.mover(patient)->vehicle == heli);
    CHECK(w.mover(heli)->transports.empty());
    CHECK((w.flags(w.slot(patient)) & (kHidden | kInVehicle)) == (kHidden | kInVehicle));
    SUBCASE("a second order cannot replace the casualty") {
        sim.execute(cmd::SetPosition{other, {400, 1000, 0}});
        lift(other);
        CHECK_FALSE(w.mover(other)->vehicle);
        CHECK(w.mover(heli)->stretcher_patient == patient);
    }
    SUBCASE("carry, refuse to drop aloft and then unfasten on landing") {
        sim.execute(cmd::FlyTo{heli, {900, 1400, 0}});
        run(sim, 3);
        REQUIRE(w.mover(heli)->airborne);
        sim.execute(cmd::SetPosition{heli, {900, 1400, 16}});
        sim.execute(cmd::Release{heli, ActionInsert::NewList, true});
        run(sim, 0.2f);
        CHECK(w.position(w.slot(patient)) == w.position(w.slot(heli)));
        CHECK(w.mover(heli)->stretcher_patient == patient);
        sim.execute(cmd::SetPosition{heli, {900, 1400, 15}});
        sim.execute(cmd::Release{heli, ActionInsert::NewList, true});
        run(sim, 0.2f);
        CHECK_FALSE(w.mover(heli)->stretcher_patient);
        CHECK_FALSE(w.mover(patient)->vehicle);
        CHECK((w.flags(w.slot(patient)) & (kHidden | kInVehicle)) == 0);
        CHECK(w.position(w.slot(patient)).z == doctest::Approx(0));
        CHECK(sim.persons().find(patient)->injured);
        CHECK(w.mover(engineer)->vehicle == heli);
    }
    SUBCASE("returning to base delivers the patient exactly once") {
        const auto balance = sim.money();
        sim.execute(cmd::ReturnToBase{heli});
        run(sim, 2);
        CHECK_FALSE(w.exists(heli));
        CHECK_FALSE(w.exists(engineer));
        CHECK_FALSE(w.exists(patient));
        CHECK(sim.money() == balance + 83);
    }
    SUBCASE("destruction ejects the crew and patient together") {
        sim.execute(cmd::SetFireValue{heli, {}, FireValue::DestroyVehicle, 0});
        sim.tick();
        CHECK_FALSE(w.mover(heli)->stretcher_patient);
        CHECK(w.mover(heli)->passengers.empty());
        for (const auto id : {engineer, patient}) {
            REQUIRE(w.mover(id));
            CHECK_FALSE(w.mover(id)->vehicle);
            CHECK((w.flags(w.slot(id)) & (kHidden | kInVehicle)) == 0);
            CHECK(sim.persons().find(id)->injured);
        }
    }
    SUBCASE("removing the patient clears the stretcher") {
        sim.execute(cmd::Remove{patient});
        CHECK_FALSE(w.mover(heli)->stretcher_patient);
    }
    SUBCASE("removing the helicopter also removes the stretcher patient") {
        sim.execute(cmd::Remove{heli});
        CHECK_FALSE(w.exists(patient));
        CHECK_FALSE(w.exists(engineer));
        CHECK(w.exists(other));
    }
}

TEST_CASE("water air: one bridge layer opens a crossing and consumes its load") {
    auto map = water_map();
    auto& site = map.entities.back();
    site.kind = model::MapEntityKind::Volume;
    site.name = "Unnamed";
    site.points = {{0, -250, 60}, {0, 250, 60}};
    site.reference = "pontoon";
    auto options = setup();
    options.units["layer"].type = 2;
    Simulation sim(map, options);
    REQUIRE(sim.bridge_points().size() == 1);
    const auto& point = sim.bridge_points().front();
    REQUIRE(sim.bridge_point_free(point));
    CHECK_FALSE(sim.grid().passable(MoverClass::SquadCar, 0, 0));
    const auto truck = spawn(sim, ObjectKind::Vehicle, "layer", {0, -350, 0});
    const auto second = spawn(sim, ObjectKind::Vehicle, "layer", {0, 350, 0});
    cmd::PushLadder install;
    install.object = truck;
    install.op = LadderOp::Install;
    install.number = static_cast<int>(site.id);
    sim.execute(install);
    install.object = second;
    sim.execute(install);
    run(sim, 10);
    CHECK_FALSE(sim.bridge_point_free(point));
    CHECK(sim.bridge_layer_empty(truck) != sim.bridge_layer_empty(second));
    CHECK(sim.grid().passable(MoverClass::SquadCar, 0, 0));
    CHECK(sim.grid().deck_height(0, 0) == 60);
    CHECK_FALSE(sim.grid().passable(MoverClass::SquadCar, 300, 0));
    Snapshot snap;
    sim.write_snapshot(snap);
    int sections = 0;
    for (const auto& part : snap.spawned) {
        if (part.prototype != "pontoon") continue;
        ++sections;
        CHECK(sim.world().water_air(part.id).is_bridge);
        CHECK(sim.world().water_air(part.id).bridge_point == point.id);
        REQUIRE(snap.find(part.id));
        CHECK(snap.find(part.id)->position.z == 26);
    }
    CHECK(sections == 3);

    sim.execute(cmd::Remove{truck});
    sim.execute(cmd::Remove{second});
    const auto pedestrian = spawn(sim, ObjectKind::Person, "p.e4p", {0, -550, 0});
    sim.execute(cmd::MoveTo{pedestrian, {0, 550, 0}});
    run(sim, 30);
    CHECK(sim.world().position(sim.world().slot(pedestrian)).y > 500);
}

TEST_CASE("water air: bridges and empty transporters") {
    Simulation sim(water_map(), setup());
    const ObjectId b = spawn(sim, ObjectKind::Object, "bridge_a.e4p", {-800, 0, 0});
    CHECK(sim.bridge_point_free(sim.bridge_points()[0]));
    sim.execute(cmd::SetWaterAir{b, WaterAirValue::IsBridge, 1});
    CHECK_FALSE(sim.bridge_point_free(sim.bridge_points()[0]));
    sim.execute(cmd::SetWaterAir{b, WaterAirValue::Floatage, 0.5f});
    CHECK(sim.world().water_air(b).floatage == doctest::Approx(0.5f));
    // Only the game sets these.
    sim.execute(CommandMessage{PlayerId{3}, cmd::SetWaterAir{b, WaterAirValue::IsBridge, 0}});
    CHECK(sim.world().water_air(b).is_bridge);
    CHECK(sim.mission_counter("Empty FGRR_RL") == 0);
    const auto loader = spawn(sim, ObjectKind::Vehicle, "loader", {});
    sim.execute(cmd::SetVehicleRole{loader, model::vehicle_type::kBulldozer});
    CHECK(sim.mission_counter("Empty FGRR_RL") == 1);
}

TEST_CASE("water air: boat rescue uses transport seats and survivors can be treated ashore") {
    auto map = water_map();
    map.entities.front().waiting = model::MapWaitingPoint{{0, -1, 0}, {0, 130, 0}, 250, 7};
    Simulation sim(map, setup());
    const ObjectId boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {});
    const ObjectId first = spawn(sim, ObjectKind::Person, "p.e4p", {40, 0, 0});
    const ObjectId second = spawn(sim, ObjectKind::Person, "p.e4p", {80, 0, 0});
    sim.execute(cmd::SetMaxTransports{boat, 1, true});
    for (const ObjectId id : {first, second}) {
        sim.execute(cmd::SetPersonValue{id, PersonValue::Role, static_cast<float>(PersonRole::Drowning)});
        sim.execute(cmd::SetWaterAir{id, WaterAirValue::InsideWater, 1});
    }
    sim.execute(cmd::SetObjectFlags{first, 4096}); // Mission 8 floating casualty
    sim.execute(cmd::SetMoverClass{first, static_cast<std::uint8_t>(MoverClass::Boat)});
    sim.execute(cmd::SetObjectAnimation{first, cmd::AnimOp::Play, "drown2"});
    REQUIRE(sim.mission_counter("Drowning") == 2);
    // SetRole starts both injuries at immersion. Rescue changes the role
    // of one patient, preserving the injuries and life of both.
    REQUIRE(sim.persons().find(first)->injured);
    REQUIRE(sim.persons().find(second)->injured);
    REQUIRE(sim.mission_counter("Injured Civils") == 2);
    cmd::PushOrder pickup;
    pickup.object = boat;
    pickup.kind = OrderKind::PickUp;
    for (const ObjectId id : {first, second}) {
        pickup.target = id;
        sim.execute(pickup);
        run(sim, 0.5f);
    }
    CHECK(sim.world().mover(boat)->carried_objects.empty());
    CHECK(sim.world().mover(first)->vehicle == boat);
    CHECK_FALSE(sim.inside_water(first));
    CHECK(sim.world().mover(first)->animation == 0);
    CHECK(sim.world().mover(first)->params.mover_class == MoverClass::Civilian);
    CHECK((sim.object_flags(first) & 4096) == 0);
    CHECK(!sim.world().mover(second)->vehicle);
    CHECK(sim.mission_counter("Drowning") == 1);
    CHECK(sim.mission_counter("Civils") == 1);
    CHECK(sim.mission_counter("Injured Civils") == 2);
    sim.execute(cmd::WaterAirAction{boat, WaterAirKind::EmptyBoat, kNoObject, 0, ActionInsert::NewList});
    run(sim, 0.5f);
    CHECK(!sim.world().mover(first)->vehicle);
    CHECK_FALSE(sim.inside_water(first));
    CHECK(sim.persons().find(first)->reason == InjuryReason::Drown);
    CHECK(sim.persons().find(second)->drowning());
    sim.execute(cmd::SetPosition{first, {400, 0, 0}});
    CHECK(sim.inside_water(first));
}

TEST_CASE("water navigation: a pickup stops with a moving swimmer at the bow") {
    Simulation sim(water_map(), setup());
    const auto boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {-1100, 0, 0});
    const auto swimmer = spawn(sim, ObjectKind::Person, "p.e4p", {-300, 0, 0});
    sim.execute(cmd::SetMaxTransports{boat, 1, true});
    sim.execute(cmd::SetPersonValue{swimmer, PersonValue::Role, static_cast<float>(PersonRole::Drowning)});
    sim.execute(cmd::MoveTo{boat, {-300, 0, 0}, ActionInsert::NewList, false, 0, swimmer});
    cmd::PushOrder next;
    next.object = boat;
    next.kind = OrderKind::TurnToActor;
    next.target = swimmer;
    next.point = {-300, 0, 0};
    next.insert = ActionInsert::Append;
    sim.execute(next);
    next.kind = OrderKind::PickUp;
    sim.execute(next);
    Vec3 at{-300, 0, 0};
    for (int tick = 0; tick < 200 && !sim.world().mover(swimmer)->vehicle; ++tick) {
        at.x += 100 * sim.dt();
        sim.execute(cmd::SetPosition{swimmer, at});
        sim.tick();
    }
    REQUIRE(sim.world().mover(swimmer)->vehicle == boat);
    const auto& hull = *sim.world().mover(boat);
    const float gap = at.x - sim.world().position(hull.slot).x;
    CHECK(gap >= hull.params.length * 0.5f - hull.params.max_speed * sim.dt());
    CHECK(gap <= 600);
    CHECK_FALSE(sim.persons().find(swimmer)->drowning());
}

TEST_CASE("water air: lifting a drowning person ends drowning without ending medical care") {
    Simulation sim(water_map(), setup());
    const ObjectId diver = spawn(sim, ObjectKind::Person, "p.e4p", {0, 300, 0});
    const ObjectId victim = spawn(sim, ObjectKind::Person, "p.e4p", {20, 300, 0});
    sim.execute(cmd::SetPersonValue{victim, PersonValue::Role, static_cast<float>(PersonRole::Drowning)});
    sim.execute(cmd::Lift{diver, victim, ActionInsert::NewList});
    run(sim, 1);
    REQUIRE(sim.persons().find(victim)->carried_by == diver);
    CHECK(sim.mission_counter("Drowning") == 0);
    CHECK(sim.mission_counter("Injured Persons") == 1);
}

TEST_CASE("water air: a diver swims to a drowning casualty without detouring onto shore") {
    auto map = water_map();
    test::set_area(map, 0, 64, 255, 191, 253);
    Simulation sim(map, setup());
    const auto diver = spawn(sim, ObjectKind::Person, "p.e4p", {-300, 0, 80});
    const auto victim = spawn(sim, ObjectKind::Person, "p.e4p", {300, 0, 80});
    sim.execute(cmd::SetPersonValue{victim, PersonValue::Role, static_cast<float>(PersonRole::Drowning)});
    sim.execute(cmd::MoveTo{diver, {245, 0, 0}});
    sim.execute(cmd::TurnTo{diver, {300, 0, 80}, ActionInsert::Append});
    sim.execute(cmd::Lift{diver, victim, ActionInsert::Append});
    run(sim, 1);
    const auto underway = sim.world().position(sim.world().slot(diver));
    CHECK(underway.x > -300);
    CHECK(underway.z == doctest::Approx(80));
    run(sim, 10);
    CHECK(sim.persons().find(victim)->carried_by == diver);
}

TEST_CASE("water air: the move queued before a dive stays on the underwater search site") {
    Simulation sim(water_map(), setup());
    const ObjectId diver = spawn(sim, ObjectKind::Person, "p.e4p", {0, 0, 0});
    sim.execute(cmd::MoveTo{diver, {120, 0, 0}});
    sim.execute(cmd::WaterAirAction{diver, WaterAirKind::Dive, kNoObject, 5, ActionInsert::Append});
    run(sim, 2);
    CHECK(sim.world().water_air(diver).inside_water == 1);
    CHECK(sim.world().position(sim.world().slot(diver)).x == doctest::Approx(120));
}

TEST_CASE("water air: assigned currents carry swimmers and floating debris without rewinding") {
    auto map = water_map();
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "current";
    path.points = {{0, 0, 0}, {1000, 0, 0}};
    Simulation sim(map, setup());
    const auto swimmer = spawn(sim, ObjectKind::Person, "p.e4p", {});
    sim.execute(cmd::SetPersonValue{swimmer, PersonValue::Role, static_cast<float>(PersonRole::Drowning)});
    const auto debris = spawn(sim, ObjectKind::Object, "crate.e4p", {});
    sim.execute(cmd::SetMoverClass{debris, static_cast<std::uint8_t>(MoverClass::Boat)});
    for (const auto id : {swimmer, debris}) {
        const cmd::SetObjectPath assign{id, "current", {100, cmd::PathDirection::Forward}};
        sim.execute(assign);
        run(sim, 1);
        const float first = sim.world().position(sim.world().slot(id)).x;
        CHECK(first > 50);
        sim.execute(assign);
        run(sim, 0.25f);
        const auto stop = sim.world().position(sim.world().slot(id));
        CHECK(stop.x > first);
        sim.execute(cmd::SetObjectPath{id, ""});
        run(sim, 0.5f);
        CHECK(sim.world().position(sim.world().slot(id)) == stop);
    }
    // A current assigned half way down does not send a swimmer back to where it begins.
    const auto late = spawn(sim, ObjectKind::Person, "p.e4p", {500, 60, 0});
    sim.execute(cmd::SetPersonValue{late, PersonValue::Role, static_cast<float>(PersonRole::Drowning)});
    sim.execute(cmd::SetObjectPath{late, "current", {100, cmd::PathDirection::Forward}});
    run(sim, 1);
    const float x = sim.world().position(sim.world().slot(late)).x;
    CHECK(x > 500);
    CHECK(x < 700);
}

TEST_CASE("water air: a launch rechecks the stage and trailer before releasing the boat") {
    auto map = water_map();
    map.entities.front().waiting = model::MapWaitingPoint{{0, -1, 0}, {1000, 180, 35}, 250, 6};
    auto units = setup();
    units.units["trailer"].type = 13;
    Simulation sim(map, units);
    const auto trailer = spawn(sim, ObjectKind::Vehicle, "trailer", {1000, 355, 0});
    const auto boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {1000, 355, 0});
    sim.execute(cmd::PushOrder::initial_load(trailer, boat));
    REQUIRE(sim.world().mover(boat)->loaded_on == trailer);
    const auto& stage = sim.landing_stages().front();
    const auto launch = sim.landing_point(stage, 0.7f);
    REQUIRE(launch);
    cmd::PushOrder drop;
    drop.object = trailer;
    drop.kind = OrderKind::Unload;
    drop.point = *launch;
    drop.flag_a = true;
    sim.execute(drop);
    sim.execute(cmd::SetWaitingPointActive{"tfmb1", false});
    run(sim, 0.5f);
    REQUIRE(sim.world().mover(boat)->loaded_on == trailer);
    sim.execute(cmd::SetWaitingPointActive{"tfmb1", true});
    sim.execute(cmd::SetHeading{trailer, -kPi / 2});
    sim.execute(drop);
    run(sim, 0.5f);
    REQUIRE(sim.world().mover(boat)->loaded_on == trailer);
    sim.execute(cmd::SetHeading{trailer, 0});
    const auto blocker = spawn(sim, ObjectKind::Vehicle, "boat.e4p", *launch);
    sim.execute(drop);
    run(sim, 0.5f);
    REQUIRE(sim.world().mover(boat)->loaded_on == trailer);
    sim.execute(cmd::Remove{blocker});
    sim.execute(drop);
    run(sim, 0.5f);
    CHECK_FALSE(sim.world().mover(boat)->loaded_on);
    CHECK(sim.world().position(sim.world().slot(boat)) == *launch);
    CHECK(sim.inside_water(boat));
    CHECK((sim.world().flags(sim.world().slot(boat)) & kCommandable) != 0);
    CHECK((sim.world().flags(sim.world().slot(boat)) & kNotSelectable) == 0);
    cmd::PushOrder pickup;
    pickup.object = trailer;
    pickup.kind = OrderKind::LoadUp;
    pickup.target = boat;
    sim.execute(pickup);
    run(sim, 0.5f);
    CHECK(sim.world().mover(boat)->loaded_on == trailer);
    CHECK((sim.world().flags(sim.world().slot(boat)) & kCommandable) == 0);
    CHECK((sim.world().flags(sim.world().slot(boat)) & kNotSelectable) != 0);
}

TEST_CASE("water navigation: a shore order keeps the ends of the hull afloat") {
    auto map = water_map();
    test::set_area(map, 0, 0, 127, 255, 253);
    test::set_area(map, 128, 0, 255, 255, 254);
    Simulation sim(map, setup());
    const auto boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {-1100, 0, 0});
    CHECK_FALSE(sim.place_free(boat, {-120, 0, 0}, 0));
    CHECK(sim.place_free(boat, {-120, 0, 0}, kPi / 2));
    Vec3 goal{-20, 0, 0};
    SUBCASE("centre in water") {}
    SUBCASE("centre ashore") { goal.x = 100; }
    sim.execute(cmd::MoveTo{boat, goal});
    run(sim, 15);
    const auto* mover = sim.world().mover(boat);
    CHECK(mover->actions.empty());
    const float x = sim.world().position(mover->slot).x;
    CHECK(x < -299);
    CHECK(x > -360);
}

TEST_CASE("water navigation: a low quay blocks the bow but a high span clears it") {
    auto map = water_map();
    test::set_area(map, 0, 0, 255, 255, 253);
    auto& quay = map.objects.emplace_back();
    quay.kind = model::MapObjectKind::Object;
    quay.prototype = "quay";
    auto settings = setup();
    bool high = false;
    bool turn = false;
    SUBCASE("low landing in mapped water") {}
    SUBCASE("overhead deck") { high = true; }
    SUBCASE("turn alongside the quay") { turn = true; }
    settings.collision["quay"].push_back(
        {model::CollisionShape::Type::Box, {30, 0, high ? 200.f : 10.f}, {30, 500, 10}, {}});
    Simulation sim(map, settings);
    const auto boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {turn ? -120.f : -1100.f, 0, 0});
    const auto* mover = sim.world().mover(boat);
    CHECK(sim.place_free(boat, {-200, 0, 0}, 0) == high);
    if (turn) {
        sim.execute(cmd::SetHeading{boat, kPi / 2});
        sim.execute(cmd::TurnTo{boat, {600, 0, 0}});
        run(sim, 5);
        CHECK(mover->heading > 1.3f);
    } else {
        sim.execute(cmd::MoveTo{boat, {900, 0, 0}});
        run(sim, 15);
        const float x = sim.world().position(mover->slot).x;
        if (high) {
            CHECK(x == doctest::Approx(900));
        } else {
            CHECK(x <= -300);
            CHECK(x > -400);
        }
    }
    CHECK(mover->actions.empty());
}

TEST_CASE("water navigation: a blocked return to base leaves the boat and its patient on the map") {
    auto map = water_map();
    test::set_area(map, 0, 0, 255, 255, 253);
    auto& quay = map.objects.emplace_back();
    quay.kind = model::MapObjectKind::Object;
    quay.prototype = "quay";
    auto settings = setup();
    settings.water_base = Vec3{900, 0, 0};
    settings.collision["quay"].push_back(
        {model::CollisionShape::Type::Box, {30, 0, 10}, {30, 500, 10}, {}});
    Simulation sim(map, settings);
    const auto boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {-1100, 0, 0});
    const auto patient = spawn(sim, ObjectKind::Person, "p.e4p", {-1100, 0, 0});
    sim.execute(cmd::SetMaxTransports{boat, 1, true});
    sim.execute(cmd::AddTransport{boat, patient});
    const auto& world = sim.world();
    REQUIRE(world.mover(patient)->vehicle == boat);

    sim.execute(cmd::ReturnToBase{boat});
    bool failed = false;
    for (int i = 0; i < static_cast<int>(15 / sim.dt()); ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            const auto* f = std::get_if<event::ActionFinished>(&e);
            if (f && f->object == boat && f->action == Action::Type::ReturnToBase) {
                CHECK_FALSE(f->success);
                failed = !f->success;
            }
        }
    }
    CHECK(failed);
    REQUIRE(world.mover(boat));
    REQUIRE(world.mover(patient));
    CHECK(world.mover(boat)->actions.empty());
    CHECK(world.mover(boat)->transports == std::vector{patient});
    CHECK(world.mover(patient)->vehicle == boat);
    const float x = world.position(world.mover(boat)->slot).x;
    CHECK(x <= -300);
    CHECK(x > -400);
}

TEST_CASE("water navigation: a boat can leave bow-first mooring without swinging into the quay") {
    auto map = water_map();
    test::set_area(map, 0, 0, 255, 255, 253);
    auto& quay = map.objects.emplace_back();
    quay.kind = model::MapObjectKind::Object;
    quay.prototype = "quay";
    auto settings = setup();
    auto& walls = settings.collision["quay"];
    walls.push_back({model::CollisionShape::Type::Box, {30, 0, 10}, {30, 500, 10}, {}});
    bool clear = true;
    SUBCASE("room to back away") {}
    SUBCASE("another wall immediately behind the stern") {
        walls.push_back({model::CollisionShape::Type::Box, {-635, 0, 10}, {30, 500, 10}, {}});
        clear = false;
    }
    Simulation sim(map, settings);
    const auto boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {-301, 0, 0});
    const auto* mover = sim.world().mover(boat);
    sim.execute(cmd::MoveTo{boat, {-1300, 0, 0}});
    for (int i = 0; i < static_cast<int>(15 / sim.dt()); ++i) {
        sim.tick();
        const auto at = sim.world().position(mover->slot);
        REQUIRE(sim.place_free(boat, at, mover->heading));
        if (mover->actions.empty()) break;
    }
    CHECK(mover->actions.empty());
    CHECK(sim.world().position(mover->slot).x == doctest::Approx(clear ? -1300 : -301));
}

TEST_CASE("water navigation: opposing vessels pass without touching") {
    Simulation sim(water_map(), setup());
    const auto east = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {-1500, 0, 0});
    const auto west = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {1500, 0, 0});
    sim.execute(cmd::SetHeading{west, kPi});
    sim.execute(cmd::SetMaxSpeed{east, 600});
    sim.execute(cmd::SetMaxSpeed{west, 350});
    sim.execute(cmd::MoveTo{east, {1500, 0, 0}});
    sim.execute(cmd::MoveTo{west, {-1500, 0, 0}});
    const auto hull = [&](ObjectId id) {
        const auto* mover = sim.world().mover(id);
        const auto at = sim.world().position(mover->slot);
        return Obstacle{at.x, at.y, 300, 60, mover->heading, 30, 150, id};
    };
    for (int i = 0; i < static_cast<int>(35 / sim.dt()); ++i) {
        sim.tick();
        REQUIRE_FALSE(overlaps(hull(east), hull(west)));
    }
    CHECK(hull(east).x == doctest::Approx(1500));
    CHECK(hull(west).x == doctest::Approx(-1500));
}

TEST_CASE("water navigation: map current changes the actual cruising speed") {
    auto map = water_map();
    map.environment.current_direction = {1, 0, 0};
    map.environment.current_min = 0.4f;
    map.environment.current_max = 1.2f;
    Simulation sim(map, setup());
    float direction = 1;
    SUBCASE("downstream") {}
    SUBCASE("upstream") { direction = -1; }
    const auto boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {-1500 * direction, 0, 0});
    if (direction < 0) sim.execute(cmd::SetHeading{boat, kPi});
    sim.execute(cmd::SetMaxSpeed{boat, 350});
    sim.execute(cmd::MoveTo{boat, {1500 * direction, 0, 0}});
    run(sim, 3);
    const auto x = [&] { return sim.world().position(sim.world().slot(boat)).x; };
    const float before = x();
    sim.tick();
    CHECK((x() - before) / sim.dt() == doctest::Approx(direction > 0 ? 420 : -140));
}

TEST_CASE("water air: a boat waits for the one in its way and then gets past it") {
    Simulation sim(water_map(), setup());
    const ObjectId moored = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {0, 0, 0});
    const ObjectId boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {-1500, 0, 0});
    sim.execute(cmd::SetMaxSpeed{boat, 600});
    sim.execute(cmd::MoveTo{boat, {1400, 0, 0}});
    const auto x = [&] { return sim.world().position(sim.world().slot(boat)).x; };
    run(sim, 4);
    CHECK(x() > -1400);
    CHECK(x() < -550); // the hulls are 600 long: it has not run into the moored one
    for (int i = 0; i < static_cast<int>(30 / sim.dt()); ++i) {
        sim.tick();
        const auto* mover = sim.world().mover(boat);
        const auto at = sim.world().position(mover->slot);
        const Obstacle hull{at.x, at.y, 300, 60, mover->heading, 30, 150, boat};
        const Obstacle fixed{0, 0, 300, 60, 0, 30, 150, moored};
        REQUIRE_FALSE(overlaps(hull, fixed));
        REQUIRE(sim.grid().passable(MoverClass::Boat, at.x, at.y));
    }
    CHECK(x() > 1200);
    CHECK(sim.world().position(sim.world().slot(moored)).x == doctest::Approx(0));
}

TEST_CASE("water air: the Dive command lets a person cross a bank in both directions at surface height") {
    auto map = water_map();
    auto& liquid = map.entities.emplace_back();
    liquid.kind = model::MapEntityKind::Liquid;
    liquid.area = model::MapPolygon{{{-800, -128, 25}, {800, -128, 25}, {800, 128, 25}, {-800, 128, 25}}, {}, {}};
    bool blocked = false;
    SUBCASE("open bank") {}
    SUBCASE("no direct connection through an impassable bank") {
        test::set_area(map, 0, 140, 255, 147, 255);
        blocked = true;
    }
    Simulation sim(map, setup());
    const Vec3 shore{0, 500, 0};
    const auto diver = spawn(sim, ObjectKind::Person, "p.e4p", shore);
    const auto at = [&] { return sim.world().position(sim.world().slot(diver)); };
    sim.execute(cmd::AssignCommand{diver, "Dive"});
    sim.execute(cmd::MoveTo{diver, {0, 0, -300}});
    run(sim, 10);
    if (blocked) {
        CHECK(at() == shore);
        return;
    }
    REQUIRE(sim.inside_water(diver));
    CHECK(at().y == doctest::Approx(0));
    CHECK(at().z == doctest::Approx(25));
    sim.execute(cmd::MoveTo{diver, shore});
    run(sim, 10);
    CHECK_FALSE(sim.inside_water(diver));
    CHECK(distance_xy(at(), shore) < sim.grid().cell_size());
    CHECK(at().z == doctest::Approx(sim.ground_height(shore.x, shore.y)));
}

TEST_CASE("water air: interruption during a dive restores visibility and the previous water override") {
    auto options = setup();
    options.person_actions.clip_seconds["diverdown"] = 0.5f;
    options.person_actions.clip_seconds["diverup"] = 0.5f;
    Simulation sim(water_map(), options);
    const auto diver = spawn(sim, ObjectKind::Person, "p.e4p", {});
    const auto hidden = [&] { return (sim.world().flags(sim.world().slot(diver)) & kHidden) != 0; };
    int initial = -1;
    SUBCASE("position alone") {}
    SUBCASE("the script forced inside water") {
        sim.execute(cmd::SetWaterAir{diver, WaterAirValue::InsideWater, 1});
        initial = 1;
    }
    sim.execute(cmd::WaterAirAction{diver, WaterAirKind::Dive, {}, 1, ActionInsert::NewList});
    run(sim, 0.25f);
    CHECK_FALSE(hidden());
    REQUIRE_FALSE(sim.world().mover(diver)->actions.empty());
    CHECK(sim.animation_name(sim.world().mover(diver)->actions.front().path) == "diverdown");
    run(sim, 0.5f);
    REQUIRE(hidden());
    sim.execute(cmd::ClearActions{diver});
    CHECK_FALSE(hidden());
    CHECK(sim.world().water_air(diver).inside_water == initial);
}

TEST_CASE("water air: a diver marks one object in the site even without a linked occupant") {
    auto map = water_map();
    auto& bubbles = map.objects.emplace_back();
    bubbles.id = 1;
    bubbles.prototype = bubbles.name = "bubbles";
    bubbles.position = {100, 0, -5};
    constexpr float limit = std::numeric_limits<float>::max();
    bubbles.bounds = {{-limit, -limit, -limit}, {limit, limit, limit}};
    auto& site = map.entities.emplace_back();
    site.kind = model::MapEntityKind::VirtualObject;
    site.reference = "Diver";
    site.area = model::MapPolygon{{{-50, -100, 0}, {500, -100, 0}, {500, 100, 0}, {-50, 100, 0}}, {}, {}};
    model::TerrainTypes types;
    auto& terrain = types.types.emplace_back();
    terrain.name = site.reference;
    terrain.speed[static_cast<std::size_t>(MoverClass::Diver)] = 1;
    auto options = setup();
    options.terrain_types = &types;
    options.dive_marker = "buoy";
    Simulation sim(map, options);
    const auto diver = spawn(sim, ObjectKind::Person, "p.e4p", {});
    const auto outside = spawn(sim, ObjectKind::Vehicle, "wreck", {-80, 0, 0});
    const auto target = spawn(sim, ObjectKind::Vehicle, "wreck", {350, 0, -80});
    std::vector<MissionCall> results;
    sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind == MissionCall::Kind::PostAction && call.name == "EActionDive") results.push_back(call);
        return 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    const auto search = [&] {
        sim.execute(cmd::WaterAirAction{diver, WaterAirKind::Dive, {}, 1, ActionInsert::NewList});
        run(sim, 1.5f);
    };
    search();
    CHECK((sim.object_flags(sim.world().find_by_name("bubbles")) & 2048) == 0);
    CHECK((sim.object_flags(outside) & 2048) == 0);
    CHECK((sim.object_flags(target) & 2048) != 0);
    const auto marker = sim.world().find_by_name("fgrr_signal");
    REQUIRE(marker);
    CHECK(sim.world().water_air(marker).marked_object == target);
    CHECK(sim.world().water_air(target).dive_marker == marker);
    REQUIRE(results.size() == 1);
    CHECK(results[0].object == diver);
    CHECK(results[0].params[0] == static_cast<std::int32_t>(target.value));
    CHECK(results[0].params[1] == static_cast<std::int32_t>(marker.value));
    CHECK(results[0].params[2] == 1);
    const auto count = sim.world().size();
    search();
    CHECK(sim.world().size() == count);
    REQUIRE(results.size() == 2);
    CHECK(results[1].params[0] == -1);
    CHECK(results[1].params[1] == -1);
    CHECK(results[1].params[2] == 1);
    sim.execute(cmd::Remove{target});
    CHECK_FALSE(sim.world().exists(marker));
}

TEST_CASE("water air: a dive compares the site ceiling with placed bounds before collision hulls") {
    auto map = water_map();
    auto& site = map.entities.emplace_back();
    site.kind = model::MapEntityKind::VirtualObject;
    site.reference = "Diver";
    site.area = model::MapPolygon{{{-50, -100, 0}, {500, -100, 0}, {500, 100, 0}, {-50, 100, 0}}, {}, {}};
    site.bounds = Aabb{{-50, -100, -500}, {500, 100, 0}};
    model::TerrainTypes types;
    auto& terrain = types.types.emplace_back();
    terrain.name = site.reference;
    terrain.speed[static_cast<std::size_t>(MoverClass::Diver)] = 1;
    auto& post = map.objects.emplace_back();
    post.id = 1;
    post.prototype = post.name = "post";
    post.position = {150, 0, -50};
    post.bounds = {{140, -10, -50}, {160, 10, 5}};
    auto& wreck = map.objects.emplace_back();
    wreck.id = 2;
    wreck.kind = model::MapObjectKind::Vehicle;
    wreck.prototype = wreck.name = "wreck";
    wreck.position = {350, 0, -200};
    wreck.bounds = {{250, -50, -210}, {450, 50, -1}};
    auto options = setup();
    options.terrain_types = &types;
    options.collision["wreck"].push_back({model::CollisionShape::Type::Box, {0, 0, 100}, {100, 50, 110}, {}});
    Simulation sim(map, options);
    const auto diver = spawn(sim, ObjectKind::Person, "p.e4p", {});
    sim.execute(cmd::WaterAirAction{diver, WaterAirKind::Dive, {}, 1, ActionInsert::NewList});
    run(sim, 1.5f);
    CHECK((sim.object_flags(sim.world().find_by_name("post")) & 2048) == 0);
    CHECK((sim.object_flags(sim.world().find_by_name("wreck")) & 2048) != 0);
}

TEST_CASE("water air: the drowning role starts a drain once and preserves subsequent life writes") {
    Simulation sim(water_map(), setup());
    const auto swimmer = spawn(sim, ObjectKind::Person, "p.e4p", {});
    const cmd::SetPersonValue start{swimmer, PersonValue::Role, static_cast<float>(PersonRole::Drowning)};
    sim.execute(start);
    const auto* p = sim.persons().find(swimmer);
    REQUIRE(p);
    REQUIRE(p->injured);
    CHECK(p->reason == InjuryReason::Drown);
    sim.execute(cmd::SetPersonValue{swimmer, PersonValue::Life, 50});
    sim.execute(cmd::SetPersonValue{swimmer, PersonValue::InjuredLifeDrain, 2});
    sim.execute(start);
    CHECK(p->life == doctest::Approx(50));
    run(sim, 1);
    CHECK(p->life < 50);
    CHECK(p->life > 47);
}

TEST_CASE("water air: a jump finds room on the liquid and only non-divers start drowning") {
    auto map = water_map();
    auto& liquid = map.entities.emplace_back();
    liquid.kind = model::MapEntityKind::Liquid;
    liquid.area = model::MapPolygon{{{-800, -128, 40}, {800, -128, 40}, {800, 128, 40}, {-800, 128, 40}}, {}, {}};
    Simulation sim(map, setup());
    const auto actor = spawn(sim, ObjectKind::Person, "p.e4p", {0, 400, 0});
    const Vec3 occupied{0, 0, 40};
    spawn(sim, ObjectKind::Person, "p.e4p", occupied);
    bool diver = false;
    SUBCASE("swimmer") {}
    SUBCASE("diver") {
        sim.execute(cmd::AssignCommand{actor, "Dive"});
        diver = true;
    }
    cmd::PushOrder jump;
    jump.object = actor;
    jump.kind = OrderKind::Jump;
    jump.point = {0, 0, -600};
    sim.execute(jump);
    run(sim, 2);
    Snapshot view;
    sim.write_snapshot(view);
    const auto* shown = view.find(actor);
    REQUIRE(shown);
    CHECK(shown->position.z == doctest::Approx(40));
    CHECK(distance_xy(shown->position, occupied) > 0);
    CHECK(distance_xy(shown->position, occupied) <= 200);
    CHECK(sim.inside_water(actor));
    CHECK(sim.persons().find(actor)->injured == !diver);
    CHECK(sim.persons().find(actor)->drowning() == !diver);
    CHECK((shown->pose.bits & kPoseSwimming) != 0);
    CHECK(((shown->pose.bits & kPoseDiver) != 0) == diver);
    CHECK(((shown->pose.bits & kPoseDrowning) != 0) == !diver);
}
