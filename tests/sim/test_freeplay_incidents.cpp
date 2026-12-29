// Script-less freeplay director (oe::sim::Simulation, Specs/fp_params_*.xml).
#include "oe/model/vehicle_type.hpp"
#include "freeplay_fixture.hpp"

#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <set>

using namespace oe;
using namespace oe::sim;

using oe::sim::test::make_freeplay_setup;
using oe::sim::test::run_rescue;

TEST_CASE("sim freeplay: a pickpocket must reach a second civilian before the call") {
    auto setup = make_freeplay_setup(42);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPPickpocketing";
    def.params = {{"Armed", "0"}, {"MaxDistance", "10"}};
    def.average_frequency = 100000;
    Simulation sim(setup);
    const auto first = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "first", {}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.world().size() == 1);
    const auto second = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "second", {501, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "owned", {}, 0, kHostPlayer});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.world().mover(first)->actions.empty());
    CHECK(sim.world().mover(second)->actions.empty());
    sim.execute(cmd::SetPosition{second, {500, 0, 0}});
    sim.tick();
    CHECK(sim.freeplay_tasks().empty());
    const auto id = sim.world().mover(first)->actions.empty() ? second : first;
    const auto victim = id == first ? second : first;
    REQUIRE_FALSE(sim.world().mover(id)->actions.empty());
    CHECK(sim.persons().find(id)->role == PersonRole::Civilian);
    sim.execute(cmd::SetEventFrequency{0});
    SUBCASE("another order interrupts the theft without being replaced") {
        sim.execute(cmd::Wait{id, 10, ActionInsert::NewList});
        sim.tick();
        CHECK(sim.freeplay_tasks().empty());
        REQUIRE_FALSE(sim.world().mover(id)->actions.empty());
        CHECK(sim.world().mover(id)->actions.front().type == Action::Type::Wait);
        return;
    }
    SUBCASE("a lost victim cancels without score or announcement") {
        sim.execute(cmd::Remove{victim});
        for (int i = 0; i < 80; ++i) sim.tick();
        CHECK(sim.freeplay_tasks().empty());
        CHECK(sim.freeplay_score() == 0);
        CHECK(sim.persons().find(id)->role == PersonRole::Civilian);
        CHECK(sim.world().mover(id)->actions.empty());
        return;
    }
    SUBCASE("theft and flight") {}
    for (int i = 0; i < 200 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == id);
    CHECK(sim.world().mover(id)->equipment == model::kEquipNone);
    CHECK(sim.persons().find(id)->behaviour == static_cast<int>(GangsterBehaviour::CivilUnarmed));
    CHECK(distance_xy(sim.freeplay_events().front().position, sim.world().position(sim.world().slot(victim))) < 80);
    const auto* witness = sim.world().mover(victim);
    REQUIRE_FALSE(witness->actions.empty());
    CHECK(witness->actions.front().type == Action::Type::SwitchAnim);
    CHECK(sim.animation_name(witness->actions.front().path) == "demonstrate");
    CHECK(witness->actions.front().value == doctest::Approx(20));
    const auto start = sim.world().position(sim.world().slot(id));
    for (int i = 0; i < 40; ++i) sim.tick();
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(id));
    CHECK((snap.find(id)->flags & kFleeingSuspect) != 0);
    CHECK(distance_xy(snap.find(id)->position, start) > 10);
    sim.execute(cmd::KillPerson{id});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == -def.worth);
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);
}

TEST_CASE("sim freeplay: armed pickpocket takes the nearest escape segment") {
    auto setup = make_freeplay_setup(47);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPPickpocketing";
    def.params["Armed"] = "100";
    auto map = test::flat_map();
    for (const auto& name : {"carescapepath", "escapepath1", "EscapePath2"}) {
        auto& e = map.entities.emplace_back();
        e.kind = model::MapEntityKind::Path;
        e.name = name;
        e.points = {{0, 150, 0}, {100, 150, 0}};
    }
    map.entities[0].points = {{0, 0, 0}, {1000, 0, 0}};
    map.entities[2].points = {{-1500, 40, 0}, {1500, 40, 0}};
    Simulation sim(map, setup);
    for (float x : {0.f, 30.f})
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "guest", {x, 0, 0}, 0, kNoPlayer});
    for (int i = 0; i < 50 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    const auto suspect = sim.freeplay_events().front().target;
    CHECK(sim.persons().find(suspect)->behaviour == static_cast<int>(GangsterBehaviour::AttackSquad));
    CHECK(sim.persons().find(suspect)->escape_path == "EscapePath2");
    const auto* m = sim.world().mover(suspect);
    CHECK(m->equipment == model::kEquipPistol);
    REQUIRE_FALSE(m->actions.empty());
    CHECK(m->actions.front().type == Action::Type::FollowPath);
    CHECK(m->actions.front().path == 2);
    sim.execute(cmd::SetEventFrequency{0});
    const auto officer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "officer", {}, 0, kHostPlayer});
    sim.execute(cmd::Arrest{officer, suspect, false, ActionInsert::NewList});
    for (int i = 0; i < 120 && !sim.freeplay_events().empty(); ++i) sim.tick();
    CHECK(sim.persons().find(suspect)->arrested);
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == def.worth);
}

TEST_CASE("sim freeplay: a pickpocket who leaves the map is a failed call") {
    auto setup = make_freeplay_setup(47);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPPickpocketing";
    auto map = test::flat_map();
    auto& e = map.entities.emplace_back();
    e.kind = model::MapEntityKind::Path;
    e.name = "escapepath";
    e.points = {{-1500, 40, 0}, {1500, 40, 0}};
    Simulation sim(map, setup);
    for (float x : {0.f, 30.f})
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "guest", {x, 0, 0}, 0, kNoPlayer});
    for (int i = 0; i < 50 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0});
    sim.execute(cmd::Remove{sim.freeplay_events().front().target});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);
}

TEST_CASE("sim freeplay: shoplifting needs a shop, two occupants and a pedestrian escape path") {
    auto setup = make_freeplay_setup(44);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventShopLifting";
    def.params = {{"IsArmed", "100"}, {"VictimWaitTime", "2"}, {"VictimMoveDistance", "4"},
                  {"VictimWaveTime", "3"}};
    model::UnitDoor door;
    door.id = 1;
    door.entrance = true;
    setup.units["store"].doors.push_back(door);
    auto map = test::flat_map();
    auto& e = map.entities.emplace_back();
    e.kind = model::MapEntityKind::Path;
    e.name = "escapepath03";
    e.points = {{400, 0, 0}, {1700, 0, 0}};
    bool valid = true, both_inside = true;
    std::string name = "shop";
    SUBCASE("a shop-like name is not a shop") {
        name = "workshop";
        valid = false;
    }
    SUBCASE("a vehicle escape path is not a pedestrian path") {
        e.name = "carescapepath";
        valid = false;
    }
    SUBCASE("a shopper outdoors cannot be the second occupant") { valid = both_inside = false; }
    SUBCASE("the witness comes out, waves and returns") {}
    Simulation sim(map, setup);
    const auto shop = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "store", name, {}, 0, kNoPlayer});
    std::vector<ObjectId> people;
    for (float x : {-60.f, -90.f}) {
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "guest", {x, 0, 0}, 0, kNoPlayer});
        if (both_inside || people.empty()) {
            sim.execute(cmd::SetPersonBehaviour{id, cmd::BehaviourSetting::EnteredHouse,
                                                0, false, {}, shop});
        }
        people.push_back(id);
    }
    sim.tick();
    if (!valid) {
        CHECK(sim.freeplay_events().empty());
        for (const auto id : people) CHECK(sim.persons().find(id)->role == PersonRole::Civilian);
        return;
    }
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0});
    const auto suspect = sim.freeplay_events().front().target;
    const auto victim = people[0] == suspect ? people[1] : people[0];
    const auto original = sim.world().position(sim.world().slot(victim));
    CHECK(sim.freeplay_events().front().position == original);
    CHECK(sim.persons().find(suspect)->behaviour == static_cast<int>(GangsterBehaviour::CivilArmed));
    for (int i = 0; i < 120 && sim.world().mover(suspect)->house; ++i) sim.tick();
    CHECK_FALSE(sim.world().mover(suspect)->house);
    CHECK(sim.persons().find(suspect)->fleeing);
    CHECK(sim.world().mover(victim)->house == shop);
    const auto* m = sim.world().mover(victim);
    for (int i = 0; i < 300 && !m->actions.empty() && m->actions.front().type != Action::Type::SwitchAnim; ++i)
        sim.tick();
    REQUIRE_FALSE(m->actions.empty());
    CHECK(sim.animation_name(m->actions.front().path) == "wavehelp");
    CHECK(m->actions.front().value == doctest::Approx(3));
    CHECK(sim.world().position(m->slot).x == doctest::Approx(200).epsilon(0.1));
    for (int i = 0; i < 400 && !m->actions.empty(); ++i) sim.tick();
    CHECK(m->house == shop);
    CHECK(distance_xy(sim.world().position(m->slot), original) < 20);
}

TEST_CASE("sim freeplay: explosions require a single matching fire child and use the marker position") {
    auto setup = make_freeplay_setup(19, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPGasExplosion";
    def.supervisor_start = "ID_SUPERV_EVENT32";
    model::FireMaterials materials = *setup.fire.materials;
    setup.fire.materials = &materials;
    for (const auto* name : {"GasExplosion", "BombExplosion"}) {
        auto mat = materials.materials.front();
        mat.name = name;
        materials.materials.push_back(mat);
        auto proto = setup.fire.prototypes.at("crate.e4p");
        proto.children.front().material = name;
        const std::string key = name[0] == 'G' ? "gas" : "bomb";
        setup.fire.prototypes[key] = proto;
        proto.children.push_back(proto.children.front());
        proto.children.back().id = 2;
        setup.fire.prototypes[key + "pair"] = proto;
    }
    bool gas = true;
    SUBCASE("gas") {}
    SUBCASE("bomb") {
        gas = false;
        def.name = "EFPBombExplosion";
        def.supervisor_start = "ID_SUPERV_EVENT41";
    }
    const std::string marker = gas ? "gas" : "bomb";
    Simulation sim(setup);
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Object, gas ? "bomb" : "gas", "", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Object, marker + "pair", "", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::House, marker, "", {}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    const auto id = sim.world().next_id();
    const Vec3 at{400, 50, 0};
    sim.execute(cmd::Spawn{ObjectKind::Object, marker, "", at, 0, kNoPlayer});
    const auto fire = sim.fire().fire_child(id, std::size_t{0});
    REQUIRE(sim.fire().fire(fire).has_value());
    sim.execute(cmd::SetFireValue{id, fire, FireValue::Active, 0});
    const auto sound = sim.next_sound_id();
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == id);
    CHECK(sim.fire().is_burning(id));
    const auto* sample = sim.find_sound(sound);
    REQUIRE(sample);
    CHECK(sample->positional);
    CHECK(sample->position == at);
    const auto first = gas ? "explosion05.wav" : "explosion03.wav";
    const auto second = gas ? "explosion06.wav" : "explosion04.wav";
    CHECK((sample->path.ends_with(first) || sample->path.ends_with(second)));
    sim.execute(cmd::StopBurning{id, {}});
    sim.tick();
    CHECK(sim.freeplay_score() == 120);
}

TEST_CASE("sim freeplay: hail needs heavy rain and stages damage independently of patient rescue") {
    auto setup = make_freeplay_setup(23, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPHail";
    def.supervisor_start = "ID_SUPERV_EVENT_D02";
    def.params = {{"MinVictims", "1"}, {"MaxVictims", "2"},
                  {"MinDamagedVehicles", "2"}, {"MaxDamagedVehicles", "3"}};
    model::FreeplayWeather rain;
    rain.name = "rain";
    rain.rain = 0.5f;
    rain.min_seconds = rain.max_seconds = 60;
    setup.freeplay_params->climate = {rain};
    SUBCASE("light rain") {
        setup.freeplay_params->climate.front().rain = 0.49f;
        Simulation sim(setup);
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {}, 0, kNoPlayer});
        const auto sound = sim.next_sound_id();
        for (int i = 0; i < 250; ++i) sim.tick();
        CHECK_FALSE(sim.persons().find(id)->injured);
        CHECK(sim.next_sound_id() == sound);
        CHECK(sim.freeplay_events().empty());
    }
    SUBCASE("ten second storm") {
        Simulation sim(setup);
        const auto person = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {}, 0, kNoPlayer});
        std::vector<ObjectId> cars;
        for (int i = 0; i < 3; ++i) {
            cars.push_back(sim.world().next_id());
            sim.execute(cmd::Spawn{ObjectKind::Vehicle, "crate.e4p", "", {}, 0, kNoPlayer});
        }
        const auto sound = sim.next_sound_id();
        sim.tick();
        sim.execute(cmd::SetEventFrequency{0});
        REQUIRE(sim.find_sound(sound));
        CHECK_FALSE(sim.find_sound(sound)->positional);
        CHECK(sim.find_sound(sound)->path.ends_with("hailstorm.wav"));
        Snapshot snap;
        sim.write_snapshot(snap);
        CHECK(snap.weather.hail);
        CHECK(snap.weather.rain == doctest::Approx(0.25f));
        CHECK(sim.freeplay_events().empty());
        auto smoking = [&] {
            return std::ranges::count_if(cars, [&](auto id) { return sim.fire().is_smoking(id); });
        };
        while (sim.time() < 4.9) sim.tick();
        CHECK(smoking() == 0);
        while (sim.time() < 5.2) sim.tick();
        CHECK(smoking() == 1);
        REQUIRE(sim.freeplay_events().size() == 1);
        const auto car = sim.freeplay_events().front().target;
        CHECK(sim.fire().is_smoking(car));
        CHECK(sim.fire().energy(car) == 0);
        CHECK_FALSE(sim.persons().find(person)->injured);
        while (sim.time() < 10.2) sim.tick();
        sim.write_snapshot(snap);
        CHECK_FALSE(snap.weather.hail);
        CHECK(snap.weather.rain == doctest::Approx(0.5f));
        CHECK(sim.persons().find(person)->injured);
        CHECK(smoking() == 2);
        sim.execute(cmd::Remove{person});
        sim.tick();
        CHECK(sim.freeplay_events().size() == 1);
        for (const auto id : cars) {
            if (sim.fire().is_smoking(id)) sim.execute(cmd::Remove{id});
        }
        sim.tick();
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == 120);
    }
    SUBCASE("a storm without vehicles announces a patient and waits before failure") {
        def.params["MinDamagedVehicles"] = "0";
        def.params["MaxDamagedVehicles"] = "0";
        setup.freeplay_params->cleanup.wait_min = setup.freeplay_params->cleanup.wait_max = 2;
        Simulation sim(setup);
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {}, 0, kNoPlayer});
        sim.tick();
        sim.execute(cmd::SetEventFrequency{0});
        while (sim.time() < 10.2) sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        CHECK(sim.freeplay_events().front().target == id);
        sim.execute(cmd::KillPerson{id});
        const auto death = sim.time();
        while (sim.time() < death + 1.7) sim.tick();
        CHECK(sim.freeplay_events().size() == 1);
        while (sim.time() < death + 2.1) sim.tick();
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);
    }
    SUBCASE("no victims or cars are manufactured") {
        Simulation sim(setup);
        const auto id = sim.world().next_id();
        sim.tick();
        sim.execute(cmd::SetEventFrequency{0});
        while (sim.time() < 10.2) sim.tick();
        CHECK(sim.world().next_id() == id);
        CHECK(sim.freeplay_tasks().empty());
    }
}

TEST_CASE("sim freeplay: lightning checks distances on the ground and flashes even on a miss") {
    auto setup = make_freeplay_setup(17, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventFlashStrike";
    def.params = {{"DamageRadius", "10"}, {"SearchDamageRounds", "3"}};
    SUBCASE("a civilian at the limit is injured by energy") {
        Simulation sim(setup);
        const auto patient = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {6, 8, 200}, 0, kNoPlayer});
        sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        CHECK(sim.freeplay_events().front().target == patient);
        CHECK(sim.persons().find(patient)->reason == InjuryReason::Energy);
    }
    SUBCASE("no eligible target") {
        float x = 11;
        SUBCASE("zero search rounds") {
            def.params["SearchDamageRounds"] = "0";
            x = 0;
        }
        SUBCASE("outside the damage radius") {}
        Simulation sim(setup);
        const auto crate = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "", {x, 0, 0}, 0, kNoPlayer});
        sim.tick();
        CHECK(sim.weather().flash_until > sim.time());
        CHECK(sim.freeplay_events().empty());
        CHECK_FALSE(sim.fire().is_burning(crate));
    }
    SUBCASE("all local fires must be put out") {
        Simulation sim(setup);
        const auto a = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "", {0, 0, 0}, 0, kNoPlayer});
        const auto b = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "", {7, 0, 0}, 0, kNoPlayer});
        sim.tick();
        REQUIRE(sim.fire().is_burning(a));
        REQUIRE(sim.fire().is_burning(b));
        sim.execute(cmd::StopBurning{a, {}});
        sim.tick();
        CHECK(sim.freeplay_events().size() == 1);
        sim.execute(cmd::StopBurning{b, {}});
        sim.tick();
        CHECK(sim.freeplay_score() == 120);
    }
}

TEST_CASE("sim freeplay: lightning ignites a target and flashes once") {
    auto setup = make_freeplay_setup(17);
    setup.freeplay_params->events.front().name = "EFPEventFlashStrike";
    Simulation sim(setup);
    const auto crate = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "crate", {}, 0, kNoPlayer});
    for (int i = 0; i < 40 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.weather().flash_until > sim.time());
    CHECK(sim.fire().is_burning(crate));
    sim.execute(cmd::StopBurning{crate, {}});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == 120);
}

TEST_CASE("sim freeplay: earthquake remains open until both house and patient are resolved") {
    auto setup = make_freeplay_setup(19, 0, 100000);
    setup.freeplay_params->cleanup.wait_min = 2;
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEarthquake";
    def.params = {{"AverageNumberOfBurningHouses", "1"}, {"AverageNumberOfInjuredPersons", "1"}};
    Simulation sim(setup);
    const auto house = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::House, "crate.e4p", "home", {}, 0, kNoPlayer});
    const auto patient = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "patient", {5000, 0, 0}, 0, kNoPlayer});
    const auto sound = sim.next_sound_id();
    sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    CHECK(sim.script_camera().shake_seconds == 5);
    CHECK(sim.script_camera().shake_strength == 20);
    REQUIRE(sim.find_sound(sound));
    CHECK_FALSE(sim.find_sound(sound)->positional);
    CHECK(sim.find_sound(sound)->path.ends_with("earthquake.wav"));
    run_rescue(sim, 4.8f);
    CHECK(sim.freeplay_events().empty());
    CHECK_FALSE(sim.fire().is_burning(house));
    CHECK_FALSE(sim.persons().find(patient)->injured);
    run_rescue(sim, 0.5f);
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events()[0].target == house);
    REQUIRE(sim.persons().find(patient)->injured);
    REQUIRE(sim.fire().is_burning(house));
    sim.execute(cmd::StopBurning{house, {}});
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::KillPerson{patient, InjuryReason::Unknown});
    run_rescue(sim, 1.5f);
    REQUIRE(sim.freeplay_events().size() == 1);
    run_rescue(sim, 0.6f);
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);
}

TEST_CASE("sim freeplay: earthquake draws from existing civilians and staggers injuries") {
    auto setup = make_freeplay_setup(20, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEarthquake";
    def.params = {{"AverageNumberOfBurningHouses", "0"}, {"AverageNumberOfInjuredPersons", "4"},
                  {"CameraShakeDuration", "4"}, {"CameraShakeStrength", "12"}};
    Simulation sim(setup);
    std::vector<ObjectId> people;
    for (int i = 0; i < 2; ++i) {
        people.push_back(sim.world().next_id());
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "patient", {}, 0, kNoPlayer});
    }
    const auto next = sim.world().next_id();
    sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    CHECK(sim.script_camera().shake_strength == 12);
    run_rescue(sim, 1.5f);
    CHECK(sim.freeplay_events().empty());
    CHECK(std::ranges::count_if(people, [&](auto id) { return sim.persons().find(id)->injured; }) == 1);
    run_rescue(sim, 2.8f);
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.world().next_id() == next);
    for (auto id : people) {
        REQUIRE(sim.persons().find(id)->injured);
        sim.execute(cmd::Remove{id});
    }
    sim.tick();
    CHECK(sim.freeplay_score() == 120);
}

TEST_CASE("sim freeplay: electric shock needs a named box and a four second Use action") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPElectricShock";
    def.params["AreaRadius"] = "100";
    Simulation sim(setup);
    const auto patient = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "passerby", {50, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::SetPersonValue{patient, PersonValue::MaxLife, 1600});
    sim.execute(cmd::SetPersonValue{patient, PersonValue::InjuredLifeDrain, 0});
    const auto engineer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "engineer", {0, 50, 0}, 0, kHostPlayer});
    sim.execute(cmd::AssignCommand{engineer, "uSe"});
    const auto outside = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "outside", {500, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Object, "", "not_ebox", {}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK_FALSE(sim.persons().find(patient)->injured);

    const auto box = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "", "EBox01", {}, 0, kNoPlayer});
    sim.execute(cmd::SetObjectFlags{box, 128});
    sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == box);
    CHECK(sim.object_flags(box) == 132);
    sim.tick();
    REQUIRE(sim.persons().find(patient)->injured);
    CHECK(sim.persons().find(patient)->reason == InjuryReason::Energy);
    CHECK(sim.persons().find(patient)->life == 800);
    CHECK_FALSE(sim.persons().find(outside)->injured);
    CHECK_FALSE(sim.persons().find(engineer)->injured);

    SUBCASE("the fault stays dangerous until Use finishes and rescue is still required") {
        cmd::PushOrder use;
        use.object = engineer;
        use.kind = OrderKind::Use;
        use.target = box;
        sim.execute(use);
        sim.tick();
        CHECK(sim.world().mover(engineer)->actions.empty());
        sim.execute(cmd::SetEquipment{engineer, model::kEquipThwCase});
        sim.execute(use);
        run_rescue(sim, 3.5f);
        CHECK(sim.object_flags(box) == 132);
        sim.execute(cmd::SetPosition{outside, {0, 10, 0}});
        run_rescue(sim, 1);
        CHECK(sim.persons().find(outside)->injured);
        CHECK(sim.object_flags(box) == 128);
        REQUIRE(sim.freeplay_events().size() == 1);
        sim.execute(cmd::Remove{patient});
        sim.execute(cmd::Remove{outside});
        sim.tick();
        CHECK(sim.freeplay_score() == 120);
    }
    SUBCASE("periodic sparks and manual cancellation") {
        const auto sound = sim.next_sound_id();
        run_rescue(sim, 9.5f);
        CHECK(sim.next_sound_id() == sound);
        for (int i = 0; i < 150 && !sim.find_sound(sound); ++i) sim.tick();
        REQUIRE(sim.find_sound(sound));
        CHECK(sim.find_sound(sound)->positional);
        CHECK(sim.find_sound(sound)->path.ends_with("electricity01.wav"));
        sim.execute(cmd::FinishFreeplayEvent{sim.freeplay_events().front().id, false, 0});
        CHECK(sim.object_flags(box) == 128);
        sim.execute(cmd::SetPosition{outside, {0, 10, 0}});
        sim.tick();
        CHECK_FALSE(sim.persons().find(outside)->injured);
    }
}

namespace {

void add_drive_path(model::Map& map, const std::string& name, float y) {
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = name;
    path.points = {{-1600, y, 0}, {1600, y, 0}};
}

void add_theft_scene(model::Map& map, SimSetup& setup) {
    setup.compat.lists["car_thieves"] = {"Gangster 02"};
    setup.units["walker"].label = "gangster 02";
    auto& car = map.objects.emplace_back();
    car.id = 1;
    car.kind = model::MapObjectKind::Vehicle;
    car.name = "StolenCar";
    car.prototype = "saloon";
    car.parked = true;
    add_drive_path(map, "CarThief01", 500);
    add_drive_path(map, "carthief02", 0);
}

} // namespace

TEST_CASE("sim freeplay: car theft checks the label, parked marker, edge distance and route before entry") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventCarTheft";
    def.params["MaxRadius"] = "75";
    auto map = test::flat_map();
    add_theft_scene(map, setup);
    float gap = 75;
    SUBCASE("the radius is exclusive") {}
    SUBCASE("ordinary bystander with a matching placement name") {
        setup.units["walker"].label = "Passerby";
        gap = 20;
    }
    SUBCASE("unmarked parking space") {
        map.objects.front().name = "parking";
        gap = 20;
    }
    SUBCASE("a stationary vehicle is not necessarily parked") {
        map.objects.front().parked = false;
        gap = 20;
    }
    SUBCASE("no theft route") {
        map.entities.clear();
        gap = 20;
    }
    Simulation sim(map, setup);
    const auto car = sim.world().movers().front().id;
    const auto thief = sim.world().next_id();
    const float distance = gap + sim.world().radius_xy(sim.world().slot(car)) + 20;
    sim.execute(cmd::Spawn{ObjectKind::Person, "walker", "Gangster 02", {0, distance, 0}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.world().mover(thief)->actions.empty());
    CHECK(sim.freeplay_tasks().empty());
    CHECK(sim.persons().find(thief)->role == PersonRole::Civilian);
}

TEST_CASE("sim freeplay: car theft dispatches only after boarding and follows the nearest route") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventCarTheft";
    def.params["MaxRadius"] = "300";
    setup.freeplay_params->event_scores["CarTheft"] = 70;
    setup.freeplay_params->cleanup.wait_min = 2;
    auto map = test::flat_map();
    add_theft_scene(map, setup);
    Simulation sim(map, setup);
    const auto car = sim.world().find_by_name("StolenCar");
    REQUIRE(car);
    const auto seats = sim.world().mover(car)->max_passengers;
    const auto thief = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "walker", "", {0, 260, 0}, 0, kNoPlayer});
    sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    REQUIRE(sim.freeplay_tasks().empty());
    REQUIRE_FALSE(sim.world().mover(thief)->actions.empty());
    CHECK(sim.world().mover(thief)->actions.front().type == Action::Type::EnterVehicle);
    SUBCASE("interrupting the approach releases the car without a score") {
        sim.execute(cmd::ClearActions{thief});
        sim.tick();
        CHECK(sim.world().mover(car)->max_passengers == seats);
        CHECK(sim.freeplay_tasks().empty());
        CHECK(sim.freeplay_score() == 0);
        return;
    }
    SUBCASE("a spikestrip starts the foot chase and a dead thief fails after the cleanup delay") {
        const auto officer = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "officer", {0, 0, 0}, 0, kHostPlayer});
        sim.execute(cmd::SetEquipment{officer, model::kEquipRoadblock});
        cmd::UseEquipment place;
        place.person = officer;
        place.point = {};
        place.seconds = 0.1f;
        sim.execute(place);
        for (int i = 0; i < 150 && sim.freeplay_events().empty(); ++i) sim.tick();
        REQUIRE(sim.has_roadblock());
        REQUIRE(sim.freeplay_events().size() == 1);
        // The base game has no ground pursuit order. The strip alone must work.
        for (int i = 0; i < 20 && sim.world().mover(thief)->vehicle; ++i) sim.tick();
        REQUIRE(sim.world().mover(car)->gave_up);
        REQUIRE_FALSE(sim.world().mover(thief)->vehicle);
        CHECK(sim.freeplay_score() == 0);
        sim.execute(cmd::KillPerson{thief, InjuryReason::Shot});
        for (int i = 0; i < 35; ++i) sim.tick();
        CHECK(sim.freeplay_events().size() == 1);
        for (int i = 0; i < 4; ++i) sim.tick();
        CHECK(sim.freeplay_events().empty());
        CHECK_FALSE(sim.world().exists(thief));
        CHECK(sim.freeplay_score() == -def.worth);
    }
    SUBCASE("the car leaves the map with its driver") {
        for (int i = 0; i < 150 && sim.freeplay_events().empty(); ++i) sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        CHECK(sim.freeplay_events().front().target == car);
        CHECK(sim.persons().find(thief)->role == PersonRole::Gangster);
        CHECK(sim.persons().find(thief)->behaviour == static_cast<int>(GangsterBehaviour::AttackSquad));
        CHECK(sim.world().mover(thief)->vehicle == car);
        CHECK(sim.world().mover(car)->object_path == 1);
        CHECK(sim.vehicle_type(car) == model::vehicle_type::kGangsterGetaway);
        for (int i = 0; i < 300 && sim.world().exists(car); ++i) sim.tick();
        CHECK_FALSE(sim.world().exists(car));
        CHECK_FALSE(sim.world().exists(thief));
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == -def.worth);
        CHECK(sim.money() == -70);
        run_rescue(sim, 4);
        const auto parked = sim.world().find_by_name("StolenCar");
        REQUIRE(sim.world().mover(parked));
        CHECK(parked != car);
        CHECK(sim.world().mover(parked)->initially_parked);
        CHECK(sim.world().mover(parked)->max_passengers == seats);
        CHECK(sim.vehicle_type(parked) != model::vehicle_type::kGangsterGetaway);
    }
}

TEST_CASE("sim freeplay: amok driving requires an assigned civilian path and both escape routes") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPAmokDrive";
    def.params["MaxPathDistance"] = "150";
    setup.compat.lists["amok_drivers"] = {"racer"};
    setup.compat.lists["rail_vehicle_folders"] = {"train"};
    auto map = test::flat_map();
    add_drive_path(map, "traffic", 0);
    add_drive_path(map, "AmokDrivePath_1", 150);
    add_drive_path(map, "EscapePath_A", 0);
    SUBCASE("exact path limit") {}
    SUBCASE("no pedestrian route") {
        map.entities.pop_back();
        def.params["MaxPathDistance"] = "151";
    }
    SUBCASE("missing driver asset") {
        def.params["MaxPathDistance"] = "151";
        setup.load_prototype = [](const std::string&) { return model::PrototypeData{}; };
    }
    SUBCASE("taxi on a permitted path") {
        def.params["MaxPathDistance"] = "151";
        setup.units["car"].type = model::vehicle_type::kTaxi;
    }
    Simulation sim(map, setup);
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "", {}, 0, kNoPlayer});
    sim.execute(cmd::FollowPath{car, "traffic"});
    const auto next = sim.world().next_id();
    sim.tick();
    CHECK(sim.freeplay_tasks().empty());
    CHECK(sim.world().next_id() == next);
    CHECK(sim.world().mover(car)->passengers.empty());
    REQUIRE_FALSE(sim.world().mover(car)->actions.empty());
    CHECK(sim.world().mover(car)->actions.front().path == 0);
}

TEST_CASE("sim freeplay: amok driving hands the chase to the driver and waits for recovery") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPAmokDrive";
    setup.compat.lists["amok_drivers"] = {"racer"};
    setup.compat.lists["rail_vehicle_folders"] = {"train"};
    setup.freeplay_params->event_scores["AmokDrive"] = 90;
    setup.units["police_heli"].type = model::vehicle_type::kPoliceHeli;
    setup.units["police_heli"].mover_class = model::MoverClass::Airplane;
    auto map = test::flat_map();
    add_drive_path(map, "traffic", 0);
    add_drive_path(map, "amokdrivepath1", 400);
    add_drive_path(map, "AmokDrivePath2", 0);
    add_drive_path(map, "EscapePath_A", 150);
    Simulation sim(map, setup);
    const auto squad = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "", {800, 700, 0}, 0, kHostPlayer});
    sim.execute(cmd::FollowPath{squad, "traffic"});
    const auto train = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "Vehicles/Train/dieselloc01", "",
                            {-500, 700, 0}, 0, kNoPlayer});
    sim.execute(cmd::FollowPath{train, "traffic"});
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "", {}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    sim.execute(cmd::FollowPath{car, "traffic"});
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0});
    CHECK(sim.freeplay_events().front().target == car);
    const auto* vehicle = sim.world().mover(car);
    REQUIRE(vehicle->passengers.size() == 1);
    const auto driver = vehicle->passengers.front();
    CHECK(sim.world().prototype(sim.world().slot(driver)) == "racer");
    CHECK(sim.persons().find(driver)->role == PersonRole::Gangster);
    CHECK(sim.persons().find(driver)->behaviour == static_cast<int>(GangsterBehaviour::CivilUnarmed));
    CHECK(sim.persons().find(driver)->escape_path == "EscapePath_A");
    REQUIRE_FALSE(vehicle->actions.empty());
    CHECK(vehicle->actions.front().type == Action::Type::FollowPath);
    CHECK(vehicle->actions.front().path == 2);
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(car));
    CHECK((snap.find(car)->flags & kFleeingSuspect) != 0);

    SUBCASE("pedestrians hit by the moving car must be recovered") {
        const auto victim = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "walker", {0, 0, 0}, 0, kNoPlayer});
        sim.tick();
        REQUIRE(sim.persons().find(victim)->injured);
        CHECK(sim.persons().find(victim)->reason == InjuryReason::Energy);
        sim.execute(cmd::Remove{car});
        sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        sim.execute(cmd::Remove{victim});
        sim.tick();
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == -def.worth);
    }
    SUBCASE("losing the driver is a failure") {
        sim.execute(cmd::Remove{car});
        sim.tick();
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == -def.worth);
        CHECK(sim.money() == -90);
    }
    SUBCASE("stopping alone gives no points and arrest is remembered until removal") {
        // The helicopter must see the moving car for a whole second, so it starts near enough to
        // keep up. The other traffic waits, or it would hold the car up on the same road.
        sim.execute(cmd::ClearActions{squad});
        sim.execute(cmd::ClearActions{train});
        const auto heli = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "police_heli", "", {400, 300, 0}, 0, kHostPlayer});
        sim.execute(cmd::WaterAirAction{heli, WaterAirKind::HeliFollow, car, 0, ActionInsert::NewList});
        for (int i = 0; i < 80 && sim.world().mover(driver) && sim.world().mover(driver)->vehicle; ++i)
            sim.tick();
        REQUIRE(sim.world().mover(driver));
        REQUIRE_FALSE(sim.world().mover(driver)->vehicle);
        CHECK(sim.world().mover(car)->object_path == -1);
        CHECK(sim.follow_target(heli) == kNoObject);
        CHECK(sim.world().mover(driver)->object_path == 3);
        CHECK(sim.freeplay_events().size() == 1);
        CHECK(sim.freeplay_score() == 0);
        CHECK((sim.object_flags(car) & 16) != 0);
        sim.write_snapshot(snap);
        REQUIRE(snap.find(car));
        CHECK((snap.find(car)->flags & kFleeingSuspect) == 0);
        const auto officer = sim.world().next_id();
        const auto at = sim.world().position(sim.world().slot(driver));
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "officer", at, 0, kHostPlayer});
        sim.execute(cmd::Arrest{officer, driver, false, ActionInsert::NewList});
        for (int i = 0; i < 120 && !sim.persons().find(driver)->arrested; ++i) sim.tick();
        REQUIRE(sim.persons().find(driver)->arrested);
        sim.tick();
        sim.execute(cmd::Remove{driver});
        sim.tick();
        CHECK(sim.freeplay_events().size() == 1);
        const auto tow = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "tow", {200, 0, 0}, 0, kHostPlayer});
        cmd::PushOrder load;
        load.kind = OrderKind::LoadUp;
        load.object = tow;
        load.target = car;
        sim.execute(load);
        for (int i = 0; i < 4; ++i) sim.tick();
        REQUIRE(sim.world().mover(car)->loaded_on == tow);
        sim.execute(cmd::ReturnToBase{tow});
        for (int i = 0; i < 4; ++i) sim.tick();
        CHECK_FALSE(sim.world().exists(car));
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == def.worth);
        CHECK(sim.money() == 90);
    }
}

TEST_CASE("sim freeplay: opening call limits grow only as director scenes close") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& params = *setup.freeplay_params;
    params.min_duration_between_events = 0;
    params.rating.upper_limit_hard = 1000;
    params.events.clear();
    for (const char* type : {"EFPEventFall", "EFPEventStroke", "EFPEventShock", "EFPEventHeartAttack"}) {
        auto& event = params.events.emplace_back();
        event.name = type;
        event.enabled = true;
        event.average_frequency = 1;
    }
    Simulation sim(setup);
    for (int i = 0; i < 10; ++i)
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {100.f * static_cast<float>(i), 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::ShowFreeplayEvent{"notice", {}, "", 0});
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 2);
    sim.execute(cmd::FinishFreeplayEvent{sim.freeplay_events().front().id, true, 0});
    for (std::size_t limit = 1; limit <= 4; ++limit) {
        for (int i = 0; i < 10; ++i) sim.tick();
        REQUIRE(sim.freeplay_events().size() == limit);
        std::set<std::string> types;
        for (const auto& event : sim.freeplay_events()) CHECK(types.insert(event.type).second);
        const auto first = sim.freeplay_events().front();
        sim.execute(cmd::FinishFreeplayEvent{first.id, limit != 2, 0});
        if (limit == 1) {
            sim.tick();
            REQUIRE(sim.freeplay_events().size() == 1);
            CHECK(sim.freeplay_events().front().type != first.type);
        }
    }
}

TEST_CASE("sim freeplay: idle boost uses time since completion and respects the minimum gap") {
    auto setup = make_freeplay_setup(5, 0, 1);
    auto& params = *setup.freeplay_params;
    params.events.front().name = "EFPEventFall";
    params.events.front().average_frequency = 0.000001f;
    params.initial_event_frequency_boost = 1e12f;
    params.min_duration_between_events = 1;
    params.max_idle_duration = 0.5f;
    Simulation sim(setup);
    for (int i = 0; i < 3; ++i)
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {100.f * static_cast<float>(i), 0, 0}, 0, kNoPlayer});
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::FinishFreeplayEvent{sim.freeplay_events().front().id, true, 0});
    for (int i = 0; i < 18; ++i) sim.tick();
    CHECK(sim.freeplay_events().empty());
    for (int i = 0; i < 5; ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    for (int i = 0; i < 30; ++i) sim.tick();
    sim.execute(cmd::FinishFreeplayEvent{sim.freeplay_events().front().id, false, 0});
    for (int i = 0; i < 9; ++i) sim.tick();
    CHECK(sim.freeplay_events().empty());
    for (int i = 0; i < 4; ++i) sim.tick();
    CHECK(sim.freeplay_events().size() == 1);
}

TEST_CASE("sim freeplay: an open theft leaves room for medical calls in fair weather") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& params = *setup.freeplay_params;
    params.min_duration_between_events = 0;
    model::FreeplayWeather fair;
    fair.name = "fair";
    params.climate = {fair};
    setup.compat.max_open_events["EFPEventCarTheft"] = 1;
    auto& theft = params.events.front();
    theft.name = "EFPEventCarTheft";
    theft.average_frequency = 50;
    auto medical = theft;
    medical.name = "EFPEventFall";
    medical.average_frequency = 0.7f;
    auto lightning = theft;
    lightning.name = "EFPEventFlashStrike";
    lightning.average_frequency = 90;
    params.events.push_back(medical);
    params.events.push_back(lightning);
    auto map = test::flat_map();
    add_theft_scene(map, setup);
    Simulation sim(map, setup);
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "first patient", {800, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "crate", {}, 0, kNoPlayer});
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::FinishFreeplayEvent{sim.freeplay_events().front().id, true, 0});
    sim.execute(cmd::Spawn{ObjectKind::Person, "walker", "", {0, 80, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {1800, 80, 0}, 0, kNoPlayer});
    for (int i = 0; i < 100 && sim.freeplay_events().size() < 2; ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 2);
    const auto& events = sim.freeplay_events();
    CHECK(std::ranges::count(events, "EFPEventCarTheft", &ActiveFreeplayEvent::type) == 1);
    CHECK(std::ranges::count(events, "EFPEventFall", &ActiveFreeplayEvent::type) == 1);
}

TEST_CASE("sim freeplay: arsonist ignites nearby fuel without targeting squad equipment") {
    auto setup = make_freeplay_setup(40);
    setup.freeplay_params->events.front().name = "EFPArsonist";
    Simulation sim(setup);
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "civilian", {}, 0, kNoPlayer});
    const auto protected_id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "squad", {50, 0, 0}, 0, kHostPlayer});
    const auto fuel = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "crate", {300, 0, 0}, 0, kNoPlayer});
    for (int i = 0; i < 40 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.tick();
    CHECK(sim.fire().is_burning(fuel));
    CHECK_FALSE(sim.fire().is_burning(protected_id));
}

TEST_CASE("sim freeplay: pays Earnings at noon capped by MaxBudget") {
    auto setup = make_freeplay_setup(40);
    setup.money = 75000;
    setup.freeplay_params->start_time_seconds = 12 * 3600 - 1;
    setup.freeplay_params->earnings = 30000;
    setup.freeplay_params->max_budget = 90000;
    Simulation sim(setup);
    for (int i = 0; i < 40; ++i) sim.tick();
    CHECK(sim.money() == 90000);
}

TEST_CASE("sim freeplay: a natural noon pays earnings once up to the budget cap") {
    SimSetup setup;
    setup.freeplay = true;
    setup.freeplay_params.emplace();
    setup.money = 75000;
    Simulation sim(setup);
    CHECK(sim.day_speed() == 24);
    sim.execute(cmd::SetTimeOfDay{43198});
    sim.tick();
    CHECK(sim.money() == 75000);
    sim.execute(cmd::SetGameSpeed{0});
    sim.tick();
    CHECK(sim.money() == 75000);
    sim.execute(cmd::SetGameSpeed{1});
    sim.tick();
    CHECK(sim.money() == 105000);
    sim.tick();
    sim.execute(cmd::SetTimeOfDay{86399});
    sim.tick();
    CHECK(sim.money() == 105000);
    CHECK(sim.time_of_day() < 1);
    sim.execute(cmd::SetTimeOfDay{43201});
    sim.tick();
    CHECK(sim.money() == 105000);
    sim.execute(cmd::SetMoney{150000});
    sim.execute(cmd::SetTimeOfDay{43199});
    sim.tick();
    CHECK(sim.money() == 160000);

    setup.freeplay_params->max_budget = 0;
    Simulation capped(setup);
    capped.execute(cmd::SetTimeOfDay{43199});
    capped.tick();
    CHECK(capped.money() == 75000);
}

namespace {
// A map charge "bomb": one BombExplosion fire point that burns out fast and blasts.
void add_bomb_charge(SimSetup& setup, model::FireMaterials& materials) {
    auto mat = materials.materials.front();
    mat.name = "BombExplosion";
    mat.growth_time = 0.1f;
    mat.burn_time = 0.5f;
    mat.explodes = true;
    mat.force = 5000.0f;
    mat.force_radius = 600.0f;
    materials.materials.push_back(mat);
    setup.fire.materials = &materials;
    setup.fire.original = true; // as in a game: the charge burns for its material's own time
    auto proto = setup.fire.prototypes.at("crate.e4p");
    proto.children.front().material = "BombExplosion";
    setup.fire.prototypes["bomb"] = proto;
}
} // namespace

TEST_CASE("sim freeplay: bomber spawns fleeing gangster and resolves on arrest before detonation") {
    auto setup = make_freeplay_setup(55);
    auto& ev = setup.freeplay_params->events.front();
    ev.name = "EFPBomber";
    ev.worth = 250;
    ev.params["MinBombTime"] = "10";
    ev.params["MaxBombTime"] = "10";
    ev.params["Armed"] = "0";
    model::FireMaterials materials = *setup.fire.materials;
    add_bomb_charge(setup, materials);

    model::UnitPrototype cop_proto;
    cop_proto.person = model::PersonPrototype{};
    cop_proto.person->role = 2;
    cop_proto.person->squad_type = 11;
    cop_proto.type = 11;
    setup.units["cop.e4p"] = cop_proto;

    Simulation sim(setup);
    const auto house = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::House, "crate.e4p", "target_house", {600, 0, 0}, 0, kNoPlayer});
    const auto charge = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "bomb", "", {800, 0, 0}, 0, kNoPlayer});
    const auto bomber = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "civilian", {0, 0, 0}, 0, kNoPlayer});
    const auto cop = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "cop.e4p", "cop", {20, 0, 0}, 0, kHostPlayer});

    for (int i = 0; i < 40 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().type == "EFPBomber");
    CHECK(sim.freeplay_events().front().target == bomber);

    const PersonState* suspect = sim.persons().find(bomber);
    REQUIRE(suspect != nullptr);
    CHECK(suspect->role == PersonRole::Gangster);
    CHECK(suspect->behaviour == static_cast<std::int32_t>(GangsterBehaviour::CivilUnarmed));

    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(bomber) != nullptr);
    CHECK((snap.find(bomber)->flags & kFleeingSuspect) != 0);

    sim.execute(cmd::SetEventFrequency{0});
    sim.execute(cmd::Arrest{cop, bomber, false, ActionInsert::NewList});
    for (int i = 0; i < 120 && !sim.freeplay_events().empty(); ++i) sim.tick();

    CHECK(sim.freeplay_events().empty());
    REQUIRE(sim.persons().find(bomber) != nullptr);
    CHECK(sim.persons().find(bomber)->arrested);
    CHECK(sim.freeplay_score() == 250);
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks().front().state == TaskState::Complete);
    CHECK(!sim.fire().is_burning(house));
    CHECK_FALSE(sim.fire().is_burning(charge));

    Snapshot after;
    sim.write_snapshot(after);
    const bool exploded = std::ranges::any_of(after.recent_fire_events, [](const auto& entry) {
        return std::holds_alternative<event::Exploded>(entry.event);
    });
    CHECK_FALSE(exploded);
}

TEST_CASE("sim freeplay: bomber detonates on fuse expiry, ignites building, and fails on resolution") {
    auto setup = make_freeplay_setup(66);
    auto& ev = setup.freeplay_params->events.front();
    ev.name = "EFPBomber";
    ev.worth = 250;
    ev.params["MinBombTime"] = "0.5";
    ev.params["MaxBombTime"] = "0.5";
    model::FireMaterials materials = *setup.fire.materials;
    add_bomb_charge(setup, materials);

    Simulation sim(setup);
    const auto house = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::House, "crate.e4p", "target_house", {850, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Object, "bomb", "", {800, 0, 0}, 0, kNoPlayer});
    const auto bomber = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "civilian", {0, 0, 0}, 0, kNoPlayer});

    for (int i = 0; i < 40 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == bomber);
    sim.execute(cmd::SetEventFrequency{0});

    // Past the 0.5 s fuse, with the bomber alive and at large, the charge burns through and blasts.
    for (int i = 0; i < 60; ++i)
        sim.tick();

    CHECK(sim.fire().is_burning(house));
    // The call fails as soon as the fuse runs out.
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == -250);
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);

    Snapshot after_blast;
    sim.write_snapshot(after_blast);
    bool exploded_at_house = false;
    for (const auto& entry : after_blast.recent_fire_events) {
        if (const auto* ex = std::get_if<event::Exploded>(&entry.event)) {
            if (ex->position.x == doctest::Approx(800.0f) && ex->position.y == doctest::Approx(0.0f)) {
                exploded_at_house = true;
            }
        }
    }
    CHECK(exploded_at_house);

    // Dealing with the bomber afterwards changes nothing.
    sim.execute(cmd::KillPerson{bomber, InjuryReason::Shot});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == -250);
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);
}

TEST_CASE("sim freeplay: traffic light failure disables a signal lamp and resolves when repaired") {
    auto setup = make_freeplay_setup(11);
    setup.freeplay_params->events.front().name = "EFPEventTrafficLightFailure";

    Simulation without_lights(test::flat_map(), setup);
    for (int i = 0; i < 40; ++i) {
        without_lights.tick();
    }
    CHECK(without_lights.freeplay_events().empty());

    model::Map map = test::flat_map();
    for (int i = 0; i < 2; ++i) {
        model::MapEntity line;
        line.kind = model::MapEntityKind::VirtualObject;
        line.name = "traffic_1_" + std::to_string(i);
        line.area.emplace();
        const float y = i == 0 ? -100.f : 100.f;
        line.area->points = {{-200, y, 0}, {200, y, 0}, {200, y + 20, 0}, {-200, y + 20, 0}};
        map.entities.push_back(line);

        model::MapObject lamp;
        lamp.kind = model::MapObjectKind::Object;
        lamp.id = static_cast<std::uint32_t>(i + 1);
        lamp.name = "traffic_1_" + std::to_string(i) + "_15";
        lamp.position = {0, y, 0};
        map.objects.push_back(lamp);
    }

    Simulation sim(map, setup);
    for (int i = 0; i < 200 && sim.freeplay_events().empty(); ++i) {
        sim.tick();
    }
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0.0f});
    CHECK(sim.freeplay_events()[0].type == "EFPEventTrafficLightFailure");
    const ObjectId lamp = sim.freeplay_events()[0].target;
    CHECK((lamp == ObjectId{1} || lamp == ObjectId{2}));
    CHECK(sim.world().lights(lamp).traffic == 0);
    CHECK((sim.object_flags(lamp) & 4u) != 0);

    const Vec3 lamp_pos = sim.world().position(sim.world().slot(lamp));
    const ObjectId engineer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "engineer", lamp_pos, 0, kHostPlayer});
    cmd::PushOrder order;
    order.object = engineer;
    order.target = lamp;
    sim.execute(cmd::SetEquipment{engineer, model::kEquipThwCase});
    SUBCASE("a scripted repair") {
        order.kind = OrderKind::Repair;
        sim.execute(order);
        run_rescue(sim, 6);
    }
    SUBCASE("the engineer must finish using the light") {
        order.kind = OrderKind::Use;
        sim.execute(order);
        run_rescue(sim, 9);
        sim.execute(cmd::ClearActions{engineer});
        run_rescue(sim, 12);
        REQUIRE(sim.freeplay_events().size() == 1);
        CHECK(sim.world().lights(lamp).traffic == 0);
        CHECK((sim.object_flags(lamp) & 4u) != 0);
        sim.execute(order);
        run_rescue(sim, 11);
    }
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == 120);
    CHECK((sim.object_flags(lamp) & 4u) == 0);
    CHECK(sim.world().lights(lamp).traffic != 0);
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks()[0].state == TaskState::Complete);
}
